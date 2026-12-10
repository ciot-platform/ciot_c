/**
 * @file ciot_http_client.c
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-12-11
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#include "ciot_config.h"

#if CIOT_CONFIG_FEATURE_HTTP_CLIENT == 1 && defined(CIOT_PLATFORM_MONGOOSE)

#include "ciot_http_client.h"
#include "common/ciot_http_client_base.h"

#include <stdlib.h>
#include <string.h>
#include "mongoose.h"

typedef struct ciot_http_mg_context
{
    uint32_t generation;
    uint64_t deadline_ms;
    bool terminal;
    bool connected;
    bool headers_received;
    uint16_t status_code; // Status line received at MG_EV_HTTP_HDRS, 0 until then.
} ciot_http_mg_context_t;

struct ciot_http_client
{
    ciot_http_client_base_t base;
    struct mg_mgr *mgr;
    struct mg_connection *connection;
};

static void ciot_httpc_event_handler(struct mg_connection *c, int ev, void *ev_data);
static const char *ciot_httpc_get_method(ciot_http_client_method_t method);
static ciot_err_t ciot_http_client_send_request(struct mg_connection *c, ciot_http_client_t self);
static ciot_err_t ciot_httpc_parse_expected_size(struct mg_http_message *message, size_t *expected_size);
static bool ciot_httpc_is_chunked(struct mg_http_message *message);
static size_t ciot_httpc_buffered_body(struct mg_connection *c, struct mg_http_message *message,
                                       bool chunked, ciot_http_client_base_t *append_to);
static void ciot_http_client_terminate(struct mg_connection *c, ciot_http_client_t self);
static void ciot_http_client_close(ciot_http_client_t self);
static void ciot_http_client_fail(struct mg_connection *c, ciot_http_client_t self, ciot_err_t error);

ciot_http_client_t ciot_http_client_new(void *handle)
{
    ciot_http_client_t self = calloc(1, sizeof(struct ciot_http_client));
    if (self == NULL)
    {
        return NULL;
    }
    ciot_http_client_init(self);
    self->mgr = handle;
    return self;
}

ciot_err_t ciot_http_client_start(ciot_http_client_t self, ciot_http_client_cfg_t *cfg)
{
    return ciot_http_client_base_start((ciot_http_client_base_t *)self, cfg);
}

ciot_err_t ciot_http_client_stop(ciot_http_client_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    ciot_http_client_close(self);
    ciot_http_client_base_cancel(&self->base);
    self->base.started = false;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_request_start(ciot_http_client_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    if (self->mgr == NULL)
    {
        return CIOT_ERR_NULL_ARG;
    }
    if (ciot_httpc_get_method(self->base.request.method) == NULL)
    {
        return CIOT_ERR_NOT_SUPPORTED;
    }

    // The connection context and self->connection are published on MG_EV_OPEN, inside
    // mg_http_connect(): CONNECT, ERROR and CLOSE can be emitted before it returns, and a
    // synchronous terminal event must not be overwritten here.
    struct mg_connection *connection = mg_http_connect(self->mgr, self->base.request.url,
                                                       ciot_httpc_event_handler, self);
    if (connection == NULL)
    {
        return CIOT_ERR_CONNECTION;
    }
    return CIOT_ERR_OK;
}

bool ciot_http_client_request_busy(ciot_http_client_t self)
{
    // A cancelled connection is detached on stop(), so the request buffers are free right away.
    (void)self;
    return false;
}

static void ciot_httpc_event_handler(struct mg_connection *c, int ev, void *ev_data)
{
    ciot_http_client_t self = (ciot_http_client_t)c->fn_data;
    if (self == NULL)
    {
        return;
    }
    ciot_http_mg_context_t *context = (ciot_http_mg_context_t *)c->data;
    if (ev == MG_EV_OPEN)
    {
        memset(context, 0, sizeof(*context));
        context->generation = self->base.generation;
        context->deadline_ms = mg_millis() + self->base.request.timeout_ms;
        self->connection = c;
        return;
    }
    if (ev == MG_EV_CLOSE && self->connection == c)
    {
        // Mongoose frees c after this event: never keep a pointer to it.
        self->connection = NULL;
    }
    if (!ciot_http_client_base_is_current(&self->base, context->generation) || context->terminal)
    {
        return;
    }

    switch ((mg_event_t)ev)
    {
    case MG_EV_POLL:
        if (mg_millis() > context->deadline_ms)
        {
            // A deadline before the connection completes (DNS, SYN retries) is a connection
            // failure; after it, no status line is a timeout.
            ciot_http_client_terminate(c, self);
            ciot_http_client_fail(c, self, context->connected ? CIOT_ERR_TIMEOUT : CIOT_ERR_CONNECTION);
        }
        break;

    case MG_EV_CONNECT:
        context->connected = true;
        self->base.status.state = CIOT_HTTP_CLIENT_STATE_CONNECTED;
        if (ciot_http_client_send_request(c, self) != CIOT_ERR_OK)
        {
            ciot_http_client_terminate(c, self);
            ciot_http_client_base_finish(&self->base, 0, CIOT_ERR_SEND_DATA, false, false);
        }
        break;

    case MG_EV_HTTP_HDRS:
    {
        // Mongoose buffers the whole body before MG_EV_HTTP_MSG, and emits HDRS again on every read
        // until then. The capacity is enforced here, so a large body is never buffered: an
        // advertised length is rejected at once, chunked and close-delimited bodies as they grow.
        struct mg_http_message *message = ev_data;
        size_t expected = 0;
        ciot_err_t size_err = ciot_httpc_parse_expected_size(message, &expected);
        if (size_err == CIOT_ERR_OK)
        {
            self->base.response.expected_size = expected;
            self->base.status.expected_size = expected <= UINT32_MAX ? (uint32_t)expected : UINT32_MAX;
        }
        context->headers_received = true;
        context->status_code = (uint16_t)mg_http_status(message);
        bool chunked = ciot_httpc_is_chunked(message);
        bool overflow = size_err == CIOT_ERR_OK
                            ? expected > sizeof(self->base.response.body)
                            : size_err == CIOT_ERR_NOT_FOUND &&
                                  ciot_httpc_buffered_body(c, message, chunked, NULL) >
                                      sizeof(self->base.response.body);
        if (overflow)
        {
            ciot_httpc_buffered_body(c, message, chunked, &self->base);
            ciot_http_client_terminate(c, self);
            ciot_http_client_base_finish(&self->base, (uint16_t)mg_http_status(message),
                                         CIOT_ERR_OVERFLOW, true, false);
        }
        break;
    }

    case MG_EV_HTTP_MSG:
    {
        struct mg_http_message *message = ev_data;
        size_t expected = 0;
        ciot_err_t size_err = ciot_httpc_parse_expected_size(message, &expected);
        // Zero when the length was not advertised (chunked or close-delimited), as on ESP-IDF.
        self->base.response.expected_size = size_err == CIOT_ERR_OK ? expected : 0;
        ciot_err_t append_error = ciot_http_client_base_append_response(&self->base,
                                                                         (const uint8_t *)message->body.buf,
                                                                         message->body.len);
        bool truncated = append_error == CIOT_ERR_OVERFLOW;
        bool complete = !truncated && ((size_err == CIOT_ERR_OK && expected == message->body.len) ||
                                       size_err == CIOT_ERR_NOT_FOUND);
        ciot_http_client_terminate(c, self);
        ciot_http_client_base_finish(&self->base, (uint16_t)mg_http_status(message),
                                      truncated ? CIOT_ERR_OVERFLOW
                                                : complete ? CIOT_ERR_OK : CIOT_ERR_INVALID_RESPONSE,
                                      truncated, complete);
        break;
    }

    case MG_EV_ERROR:
        ciot_http_client_terminate(c, self);
        ciot_http_client_fail(c, self, CIOT_ERR_CONNECTION);
        break;

    case MG_EV_CLOSE:
        if (!context->terminal)
        {
            context->terminal = true;
            ciot_http_client_fail(c, self, CIOT_ERR_CONNECTION);
        }
        break;

    default:
        break;
    }
}

static ciot_err_t ciot_http_client_send_request(struct mg_connection *c, ciot_http_client_t self)
{
    ciot_http_client_base_t *base = &self->base;
    const char *method = ciot_httpc_get_method(base->request.method);
    if (method == NULL)
    {
        return CIOT_ERR_NOT_SUPPORTED;
    }

    struct mg_str host = mg_url_host(base->request.url);
    const char *uri = mg_url_uri(base->request.url);
    mg_printf(c,
              "%s %s HTTP/1.0\r\n"
              "Host: %.*s\r\n",
              method, uri, (int)host.len, host.buf);
    for (size_t i = 0; i < base->request.header_count; i++)
    {
        mg_printf(c, "%s: %s\r\n", base->request.headers[i].name,
                  base->request.headers[i].value);
    }
    if (base->request.content_type[0] != '\0' &&
        !ciot_http_client_base_has_header(base, "Content-Type"))
    {
        mg_printf(c, "Content-Type: %s\r\n", base->request.content_type);
    }
    else if (base->request.body_size > 0 &&
             !ciot_http_client_base_has_header(base, "Content-Type"))
    {
        mg_printf(c, "Content-Type: application/octet-stream\r\n");
    }
    if (!ciot_http_client_base_has_header(base, "Content-Length"))
    {
        mg_printf(c, "Content-Length: %lu\r\n",
                  (unsigned long)base->request.body_size);
    }
    mg_printf(c, "\r\n");
    if (base->request.body_size > 0)
    {
        mg_send(c, base->request.body, base->request.body_size);
    }
    return CIOT_ERR_OK;
}

static ciot_err_t ciot_httpc_parse_expected_size(struct mg_http_message *message, size_t *expected_size)
{
    struct mg_str *header = mg_http_get_header(message, "Content-Length");
    if (header == NULL)
    {
        return CIOT_ERR_NOT_FOUND;
    }
    unsigned long long parsed = 0;
    for (size_t i = 0; i < header->len; i++)
    {
        if (header->buf[i] < '0' || header->buf[i] > '9')
        {
            return CIOT_ERR_INVALID_RESPONSE;
        }
        parsed = parsed * 10U + (unsigned int)(header->buf[i] - '0');
        if (parsed > SIZE_MAX)
        {
            return CIOT_ERR_OVERFLOW;
        }
    }
    *expected_size = (size_t)parsed;
    return CIOT_ERR_OK;
}

static bool ciot_httpc_is_chunked(struct mg_http_message *message)
{
    struct mg_str *header = mg_http_get_header(message, "Transfer-Encoding");
    return header != NULL && mg_strcasecmp(*header, mg_str("chunked")) == 0;
}

static int ciot_httpc_hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/**
 * Returns how many body bytes are buffered so far, without the chunk framing of a chunked body,
 * and appends them to append_to when it is not NULL.
 */
static size_t ciot_httpc_buffered_body(struct mg_connection *c, struct mg_http_message *message,
                                       bool chunked, ciot_http_client_base_t *append_to)
{
    const char *start = message->body.buf;
    const char *end = (const char *)c->recv.buf + c->recv.len;
    if (start == NULL || start < (const char *)c->recv.buf || start > end)
    {
        return 0;
    }
    size_t raw = (size_t)(end - start);
    if (!chunked)
    {
        if (append_to != NULL)
        {
            ciot_http_client_base_append_response(append_to, (const uint8_t *)start, raw);
        }
        return raw;
    }

    size_t total = 0;
    size_t ofs = 0;
    while (ofs < raw)
    {
        size_t i = ofs;
        size_t chunk_size = 0;
        int digit;
        while (i < raw && i - ofs < sizeof(size_t) * 2 && (digit = ciot_httpc_hex_value(start[i])) >= 0)
        {
            chunk_size = (chunk_size << 4) | (size_t)digit;
            i++;
        }
        if (i == ofs)
        {
            break; // Malformed framing: Mongoose reports it.
        }
        while (i < raw && start[i] != '\r')
        {
            i++; // Chunk extensions.
        }
        if (i + 1 >= raw || start[i + 1] != '\n')
        {
            break; // Chunk size line not fully buffered yet.
        }
        i += 2;
        if (chunk_size == 0)
        {
            break;
        }
        size_t available = raw - i;
        size_t take = chunk_size < available ? chunk_size : available;
        if (append_to != NULL)
        {
            ciot_http_client_base_append_response(append_to, (const uint8_t *)start + i, take);
        }
        total += take;
        if (take < chunk_size || available - take < 2)
        {
            break;
        }
        ofs = i + chunk_size + 2;
    }
    return total;
}

// Marks the connection as finished for this client before a terminal event is published.
// Mongoose frees c on the poll after is_closing, so self->connection must not keep it.
static void ciot_http_client_terminate(struct mg_connection *c, ciot_http_client_t self)
{
    ciot_http_mg_context_t *context = (ciot_http_mg_context_t *)c->data;
    context->terminal = true;
    c->is_closing = 1;
    if (self->connection == c)
    {
        self->connection = NULL;
    }
}

/**
 * Publishes a failure that ends the request before a full response. Once the status line was
 * received, any failure is an incomplete body: INVALID_RESPONSE with the received status.
 * Before it, error is reported with http_status 0.
 */
static void ciot_http_client_fail(struct mg_connection *c, ciot_http_client_t self, ciot_err_t error)
{
    ciot_http_mg_context_t *context = (ciot_http_mg_context_t *)c->data;
    if (context->headers_received)
    {
        ciot_http_client_base_finish(&self->base, context->status_code, CIOT_ERR_INVALID_RESPONSE,
                                     false, false);
        return;
    }
    ciot_http_client_base_finish(&self->base, 0, error, false, false);
}

static void ciot_http_client_close(ciot_http_client_t self)
{
    if (self->connection != NULL)
    {
        self->connection->fn_data = NULL;
        self->connection->is_closing = 1;
        self->connection = NULL;
    }
}

static const char *ciot_httpc_get_method(ciot_http_client_method_t method)
{
    switch (method)
    {
    case CIOT_HTTP_METHOD_GET:
        return "GET";
    case CIOT_HTTP_METHOD_POST:
        return "POST";
    case CIOT_HTTP_METHOD_PUT:
        return "PUT";
    case CIOT_HTTP_METHOD_PATCH:
        return "PATCH";
    case CIOT_HTTP_METHOD_DELETE:
        return "DELETE";
    default:
        return NULL;
    }
}

#endif // CIOT_CONFIG_FEATURE_HTTP_CLIENT && CIOT_PLATFORM_MONGOOSE
