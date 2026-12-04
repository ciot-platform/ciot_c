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
    bool headers_received;
} ciot_http_mg_context_t;

struct ciot_http_client
{
    ciot_http_client_base_t base;
    struct mg_mgr *mgr;
    struct mg_connection *connection;
};

static void ciot_httpc_event_handler(struct mg_connection *c, int ev, void *ev_data);
static const char *ciot_httpc_get_method(ciot_http_client_method_t method);
static ciot_err_t ciot_httpc_send_request(struct mg_connection *c, ciot_http_client_t self);
static ciot_err_t ciot_httpc_parse_expected_size(struct mg_http_message *message, size_t *expected_size);
static void ciot_httpc_close(ciot_http_client_t self);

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
    ciot_httpc_close(self);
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

    struct mg_connection *connection = mg_http_connect(self->mgr, self->base.request.url,
                                                       ciot_httpc_event_handler, self);
    if (connection == NULL)
    {
        return CIOT_ERR_CONNECTION;
    }
    ciot_http_mg_context_t *context = (ciot_http_mg_context_t *)connection->data;
    memset(context, 0, sizeof(*context));
    context->generation = self->base.generation;
    context->deadline_ms = mg_millis() + self->base.request.timeout_ms;
    self->connection = connection;
    return CIOT_ERR_OK;
}

static void ciot_httpc_event_handler(struct mg_connection *c, int ev, void *ev_data)
{
    ciot_http_client_t self = (ciot_http_client_t)c->fn_data;
    if (self == NULL)
    {
        return;
    }
    ciot_http_mg_context_t *context = (ciot_http_mg_context_t *)c->data;
    if (!ciot_http_client_base_is_current(&self->base, context->generation) || context->terminal)
    {
        return;
    }

    switch ((mg_event_t)ev)
    {
    case MG_EV_POLL:
        if (mg_millis() > context->deadline_ms)
        {
            context->terminal = true;
            c->is_closing = 1;
            ciot_http_client_base_finish(&self->base, 0, CIOT_ERR_TIMEOUT, false, false);
        }
        break;

    case MG_EV_CONNECT:
        self->base.status.state = CIOT_HTTP_CLIENT_STATE_CONNECTED;
        if (ciot_httpc_send_request(c, self) != CIOT_ERR_OK)
        {
            context->terminal = true;
            c->is_closing = 1;
            ciot_http_client_base_finish(&self->base, 0, CIOT_ERR_SEND_DATA, false, false);
        }
        break;

    case MG_EV_HTTP_HDRS:
    {
        struct mg_http_message *message = ev_data;
        size_t expected = 0;
        if (ciot_httpc_parse_expected_size(message, &expected) == CIOT_ERR_OK)
        {
            self->base.response.expected_size = expected;
            self->base.status.expected_size = (uint32_t)expected;
        }
        context->headers_received = true;
        break;
    }

    case MG_EV_HTTP_MSG:
    {
        struct mg_http_message *message = ev_data;
        size_t expected = 0;
        ciot_err_t size_err = ciot_httpc_parse_expected_size(message, &expected);
        self->base.response.expected_size = size_err == CIOT_ERR_OK ? expected : message->body.len;
        ciot_err_t append_error = ciot_http_client_base_append_response(&self->base,
                                                                         (const uint8_t *)message->body.buf,
                                                                         message->body.len);
        bool truncated = append_error == CIOT_ERR_OVERFLOW;
        bool complete = !truncated && ((size_err == CIOT_ERR_OK && expected == message->body.len) ||
                                       size_err == CIOT_ERR_NOT_FOUND);
        context->terminal = true;
        self->connection = NULL;
        c->is_closing = 1;
        ciot_http_client_base_finish(&self->base, (uint16_t)mg_http_status(message),
                                      truncated ? CIOT_ERR_OVERFLOW
                                                : complete ? CIOT_ERR_OK : CIOT_ERR_INVALID_RESPONSE,
                                      truncated, complete);
        break;
    }

    case MG_EV_ERROR:
        context->terminal = true;
        self->connection = NULL;
        c->is_closing = 1;
        ciot_http_client_base_finish(&self->base, 0, CIOT_ERR_CONNECTION, false, false);
        break;

    case MG_EV_CLOSE:
        self->connection = NULL;
        if (!context->terminal)
        {
            context->terminal = true;
            ciot_http_client_base_finish(&self->base, 0,
                                         context->headers_received ? CIOT_ERR_INVALID_RESPONSE : CIOT_ERR_CONNECTION,
                                         false, false);
        }
        break;

    default:
        break;
    }
}

static ciot_err_t ciot_httpc_send_request(struct mg_connection *c, ciot_http_client_t self)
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

static void ciot_httpc_close(ciot_http_client_t self)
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
