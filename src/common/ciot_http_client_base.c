/**
 * @file ciot_http_client_base.c
 * @brief Portable request, response and iface semantics for HTTP clients.
 */

#include "ciot_config.h"

#if CIOT_CONFIG_FEATURE_HTTP_CLIENT == 1

#include "ciot_http_client.h"
#include "common/ciot_http_client_base.h"
#include "ciot_types.h"
#include <stdio.h>
#include <string.h>

static ciot_err_t ciot_http_client_process_data(ciot_iface_t *iface, ciot_msg_data_t *data);
static ciot_err_t ciot_http_client_get_data(ciot_iface_t *iface, ciot_msg_data_t *data);
static ciot_err_t ciot_http_client_send_data(ciot_iface_t *iface, uint8_t *data, int size);
static ciot_err_t ciot_http_client_copy_header(ciot_http_client_owned_header_t *dst,
                                                const char *name, const char *value);
static ciot_err_t ciot_http_client_copy_request_headers(ciot_http_client_base_t *base,
                                                         const ciot_http_client_request_t *request);
static bool ciot_http_client_header_value_is_valid(const char *value);
static bool ciot_http_client_url_is_valid(const char *url);
static void ciot_http_client_reset_status_metadata(ciot_http_client_base_t *base);
static bool ciot_http_client_header_equals(const char *a, const char *b);
static ciot_err_t ciot_http_client_finish_request(ciot_http_client_base_t *base,
                                                   uint32_t generation, ciot_event_type_t event_type);

ciot_err_t ciot_http_client_init(ciot_http_client_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    ciot_http_client_base_t *base = (ciot_http_client_base_t *)self;
    memset(&base->iface, 0, sizeof(base->iface));
    base->iface.ptr = self;
    base->iface.process_data = ciot_http_client_process_data;
    base->iface.get_data = ciot_http_client_get_data;
    base->iface.send_data = ciot_http_client_send_data;
    base->iface.info.type = CIOT_IFACE_TYPE_HTTP_CLIENT;
    base->status.state = CIOT_HTTP_CLIENT_STATE_IDLE;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_base_start(ciot_http_client_base_t *base, ciot_http_client_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(base);
    CIOT_ERR_NULL_CHECK(cfg);
    if (cfg->url[0] == '\0' || !ciot_http_client_url_is_valid(cfg->url))
    {
        return CIOT_ERR_INVALID_ARG;
    }
    if (!ciot_http_client_header_value_is_valid(cfg->content_type))
    {
        return CIOT_ERR_INVALID_HEADER;
    }
    base->cfg = *cfg;
    base->started = true;
    base->status.state = CIOT_HTTP_CLIENT_STATE_STARTED;
    return ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STARTED);
}

ciot_err_t ciot_http_client_process_req(ciot_http_client_t self, ciot_http_client_req_t *req)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(req);
    ciot_http_client_base_t *base = (ciot_http_client_base_t *)self;

    switch (req->which_type)
    {
    case CIOT_HTTP_CLIENT_REQ_SET_HEADER_TAG:
        return ciot_http_client_set_header(self, req->set_header.header, req->set_header.value);
    case CIOT_HTTP_CLIENT_REQ_SEND_TAG:
    {
        ciot_http_client_request_t request = {0};
        ciot_http_client_cfg_t *cfg = req->send.has_config ? &req->send.config : &base->cfg;
        request.url = cfg->url;
        request.method = cfg->method;
        request.transport = cfg->transport;
        request.timeout_ms = cfg->timeout;
        request.body = req->send.body.bytes;
        request.body_size = req->send.body.size;
        request.content_type = cfg->content_type[0] != '\0' ? cfg->content_type : NULL;
        return ciot_http_client_request(self, &request);
    }
    default:
        return CIOT_ERR_INVALID_TYPE;
    }
}

ciot_err_t ciot_http_client_get_cfg(ciot_http_client_t self, ciot_http_client_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(cfg);
    *cfg = ((ciot_http_client_base_t *)self)->cfg;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_get_status(ciot_http_client_t self, ciot_http_client_status_t *status)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(status);
    *status = ((ciot_http_client_base_t *)self)->status;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_get_response(ciot_http_client_t self, ciot_http_client_response_t *response)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(response);
    *response = ((ciot_http_client_base_t *)self)->response;
    return CIOT_ERR_OK;
}

uint32_t ciot_http_client_get_request_id(ciot_http_client_t self)
{
    return self != NULL ? ((ciot_http_client_base_t *)self)->generation : 0;
}

ciot_err_t ciot_http_client_set_header(ciot_http_client_t self, const char *name, const char *value)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(name);
    CIOT_ERR_NULL_CHECK(value);
    ciot_http_client_base_t *base = (ciot_http_client_base_t *)self;
    for (size_t i = 0; i < base->default_header_count; i++)
    {
        if (ciot_http_client_header_equals(base->default_headers[i].name, name))
        {
            return ciot_http_client_copy_header(&base->default_headers[i], name, value);
        }
    }
    if (base->default_header_count >= CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT)
    {
        return CIOT_ERR_OVERFLOW;
    }
    CIOT_ERR_RETURN(ciot_http_client_copy_header(&base->default_headers[base->default_header_count], name, value));
    base->default_header_count++;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_request(ciot_http_client_t self, const ciot_http_client_request_t *request)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(request);
    ciot_http_client_base_t *base = (ciot_http_client_base_t *)self;
    CIOT_ERR_RETURN(ciot_http_client_base_prepare(base, request, false));
    ciot_err_t err = ciot_http_client_request_start(self);
    if (err != CIOT_ERR_OK)
    {
        base->active = false;
        base->status.state = CIOT_HTTP_CLIENT_STATE_IDLE;
    }
    return err;
}

ciot_err_t ciot_http_client_send_bytes(ciot_http_client_t self, uint8_t *data, int size)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(data);
    if (size < 0)
    {
        return CIOT_ERR_INVALID_SIZE;
    }
    ciot_http_client_base_t *base = (ciot_http_client_base_t *)self;
    ciot_http_client_request_t request = {
        .url = base->cfg.url,
        .method = base->cfg.method,
        .transport = base->cfg.transport,
        .timeout_ms = base->cfg.timeout,
        .body = data,
        .body_size = (size_t)size,
        .content_type = base->cfg.content_type[0] != '\0' ? base->cfg.content_type : NULL,
    };
    CIOT_ERR_RETURN(ciot_http_client_base_prepare(base, &request, true));
    ciot_err_t err = ciot_http_client_request_start(self);
    if (err != CIOT_ERR_OK)
    {
        base->active = false;
        base->status.state = CIOT_HTTP_CLIENT_STATE_IDLE;
    }
    return err;
}

ciot_err_t ciot_http_client_base_prepare(ciot_http_client_base_t *base,
                                          const ciot_http_client_request_t *request,
                                          bool core_request)
{
    CIOT_ERR_NULL_CHECK(base);
    CIOT_ERR_NULL_CHECK(request);
    // Checked before any buffer is touched: a cancelled ESP32 worker may still be reading them.
    if (base->active || ciot_http_client_request_busy((ciot_http_client_t)base))
    {
        return CIOT_ERR_BUSY;
    }
    const char *url = request->url != NULL ? request->url : base->cfg.url;
    if (url == NULL || url[0] == '\0' || strlen(url) >= sizeof(base->request.url) ||
        !ciot_http_client_url_is_valid(url))
    {
        return CIOT_ERR_INVALID_ARG;
    }
    if (request->body_size > sizeof(base->request.body))
    {
        return CIOT_ERR_OVERFLOW;
    }
    if (request->body_size > 0 && request->body == NULL)
    {
        return CIOT_ERR_NULL_ARG;
    }
    if (request->content_type != NULL &&
        !ciot_http_client_header_value_is_valid(request->content_type))
    {
        return CIOT_ERR_INVALID_HEADER;
    }
    if (request->content_type != NULL &&
        strlen(request->content_type) >= sizeof(base->request.content_type))
    {
        return CIOT_ERR_OVERFLOW;
    }

    memset(&base->request, 0, sizeof(base->request));
    memset(&base->response, 0, sizeof(base->response));
    strcpy(base->request.url, url);
    base->request.method = request->method;
    base->request.transport = request->transport;
    base->request.timeout_ms = request->timeout_ms != 0 ? request->timeout_ms :
                               base->cfg.timeout != 0 ? base->cfg.timeout :
                               CIOT_CONFIG_HTTP_CLIENT_TIMEOUT_MS;
    base->request.body_size = request->body_size;
    if (request->body_size > 0)
    {
        memcpy(base->request.body, request->body, request->body_size);
    }
    if (request->content_type != NULL)
    {
        strcpy(base->request.content_type, request->content_type);
    }
    CIOT_ERR_RETURN(ciot_http_client_copy_request_headers(base, request));

    base->generation++;
    base->active = true;
    base->core_request = core_request;
    ciot_http_client_reset_status_metadata(base);
    base->status.state = CIOT_HTTP_CLIENT_STATE_CONNECTING;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_base_append_response(ciot_http_client_base_t *base, const uint8_t *data, size_t size)
{
    CIOT_ERR_NULL_CHECK(base);
    if (size == 0)
    {
        return CIOT_ERR_OK;
    }
    CIOT_ERR_NULL_CHECK(data);
    size_t available = sizeof(base->response.body) - base->response.body_size;
    size_t copy_size = size <= available ? size : available;
    if (copy_size > 0)
    {
        memcpy(base->response.body + base->response.body_size, data, copy_size);
        base->response.body_size += copy_size;
    }
    if (copy_size < size)
    {
        base->response.truncated = true;
    }
    return base->response.truncated ? CIOT_ERR_OVERFLOW : CIOT_ERR_OK;
}

void ciot_http_client_base_finish(ciot_http_client_base_t *base, uint16_t status_code, ciot_err_t error,
                                  bool truncated, bool complete)
{
    if (base == NULL || !base->active)
    {
        return;
    }
    base->response.status_code = status_code;
    if (error == CIOT_ERR_OK && (truncated || base->response.truncated))
    {
        error = CIOT_ERR_OVERFLOW;
    }
    else if (error == CIOT_ERR_OK && !complete)
    {
        error = CIOT_ERR_INVALID_RESPONSE;
    }
    base->response.error = error;
    base->response.truncated = truncated || base->response.truncated;
    base->response.complete = complete && !base->response.truncated;
    base->active = false;
    base->status.error = error;
    base->status.http_status = status_code;
    base->status.response_size = base->response.body_size;
    base->status.expected_size = base->response.expected_size;
    base->status.truncated = base->response.truncated;
    base->status.complete = base->response.complete;

    if (error == CIOT_ERR_TIMEOUT)
    {
        base->status.state = CIOT_HTTP_CLIENT_STATE_TIMEOUT;
    }
    else if (error != CIOT_ERR_OK)
    {
        base->status.state = CIOT_HTTP_CLIENT_STATE_ERROR;
    }
    else
    {
        base->status.state = CIOT_HTTP_CLIENT_STATE_DATA_RECEIVED;
    }

    uint32_t generation = base->generation;
    if (base->core_request && error == CIOT_ERR_OK && !base->response.truncated && complete)
    {
        ciot_event_t event = CIOT_EVENT_INIT_ZERO;
        if (base->response.body_size > sizeof(event.raw.bytes))
        {
            base->response.error = CIOT_ERR_SMALL_RAW;
            base->status.error = CIOT_ERR_SMALL_RAW;
            base->status.state = CIOT_HTTP_CLIENT_STATE_ERROR;
            ciot_http_client_finish_request(base, generation, CIOT_EVENT_TYPE_ERROR);
        }
        else
        {
            ciot_http_client_finish_request(base, generation, CIOT_EVENT_TYPE_MSG);
        }
    }
    else if (error == CIOT_ERR_OK && !base->response.truncated && complete)
    {
        ciot_http_client_finish_request(base, generation, CIOT_EVENT_TYPE_DONE);
    }
    else
    {
        ciot_http_client_finish_request(base, generation, CIOT_EVENT_TYPE_ERROR);
    }

    if (base->generation == generation && base->status.state == CIOT_HTTP_CLIENT_STATE_DATA_RECEIVED)
    {
        base->status.state = CIOT_HTTP_CLIENT_STATE_IDLE;
    }
}

void ciot_http_client_base_cancel(ciot_http_client_base_t *base)
{
    if (base == NULL)
    {
        return;
    }
    base->generation++;
    bool was_active = base->active;
    base->active = false;
    base->core_request = false;
    base->status.state = CIOT_HTTP_CLIENT_STATE_IDLE;
    memset(&base->response, 0, sizeof(base->response));
    ciot_http_client_reset_status_metadata(base);
    if (was_active)
    {
        ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STOPPED);
    }
}

bool ciot_http_client_base_is_current(const ciot_http_client_base_t *base, uint32_t generation)
{
    return base != NULL && base->active && base->generation == generation;
}

static ciot_err_t ciot_http_client_finish_request(ciot_http_client_base_t *base,
                                                   uint32_t generation, ciot_event_type_t event_type)
{
    if (!ciot_http_client_base_is_current(base, generation) && base->active == false && base->generation == generation)
    {
        if (event_type == CIOT_EVENT_TYPE_MSG)
        {
            return ciot_iface_send_event_data(&base->iface, event_type,
                                              base->response.body, (int)base->response.body_size);
        }
        return ciot_iface_send_event_type(&base->iface, event_type);
    }
    return CIOT_ERR_OK;
}

static ciot_err_t ciot_http_client_copy_header(ciot_http_client_owned_header_t *dst,
                                                const char *name, const char *value)
{
    if (name == NULL || value == NULL || name[0] == '\0')
    {
        return CIOT_ERR_INVALID_ARG;
    }
    if (!ciot_http_client_header_value_is_valid(name) ||
        !ciot_http_client_header_value_is_valid(value))
    {
        return CIOT_ERR_INVALID_HEADER;
    }
    if (ciot_http_client_header_equals(name, "Content-Length") ||
        ciot_http_client_header_equals(name, "Transfer-Encoding"))
    {
        return CIOT_ERR_INVALID_HEADER;
    }
    if (strlen(name) >= sizeof(dst->name) || strlen(value) >= sizeof(dst->value))
    {
        return CIOT_ERR_OVERFLOW;
    }
    strcpy(dst->name, name);
    strcpy(dst->value, value);
    return CIOT_ERR_OK;
}

static void ciot_http_client_reset_status_metadata(ciot_http_client_base_t *base)
{
    base->status.error = CIOT_ERR_OK;
    base->status.http_status = 0;
    base->status.response_size = 0;
    base->status.expected_size = 0;
    base->status.truncated = false;
    base->status.complete = false;
}

// The URL goes verbatim into the request line, so CR/LF, spaces and other control characters
// could inject headers or a second request.
static bool ciot_http_client_url_is_valid(const char *url)
{
    for (const unsigned char *p = (const unsigned char *)url; *p != '\0'; p++)
    {
        if (*p <= ' ' || *p == 0x7F)
        {
            return false;
        }
    }
    return true;
}

static bool ciot_http_client_header_value_is_valid(const char *value)
{
    for (const char *p = value; *p != '\0'; p++)
    {
        if (*p == '\r' || *p == '\n')
        {
            return false;
        }
    }
    return true;
}

static bool ciot_http_client_header_equals(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
    {
        return false;
    }
    while (*a != '\0' && *b != '\0')
    {
        char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + ('a' - 'A')) : *a;
        char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + ('a' - 'A')) : *b;
        if (ca != cb)
        {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
}

bool ciot_http_client_base_has_header(const ciot_http_client_base_t *base, const char *name)
{
    if (base == NULL || name == NULL)
    {
        return false;
    }
    for (size_t i = 0; i < base->request.header_count; i++)
    {
        if (ciot_http_client_header_equals(base->request.headers[i].name, name))
        {
            return true;
        }
    }
    return false;
}

static ciot_err_t ciot_http_client_copy_request_headers(ciot_http_client_base_t *base,
                                                         const ciot_http_client_request_t *request)
{
    for (size_t i = 0; i < base->default_header_count; i++)
    {
        CIOT_ERR_RETURN(ciot_http_client_copy_header(&base->request.headers[base->request.header_count],
                                                     base->default_headers[i].name,
                                                     base->default_headers[i].value));
        base->request.header_count++;
    }
    for (size_t i = 0; i < request->header_count; i++)
    {
        if (request->headers == NULL)
        {
            return CIOT_ERR_NULL_ARG;
        }
        bool replaced = false;
        for (size_t j = 0; j < base->request.header_count; j++)
        {
            if (ciot_http_client_header_equals(base->request.headers[j].name, request->headers[i].name))
            {
                CIOT_ERR_RETURN(ciot_http_client_copy_header(&base->request.headers[j],
                                                             request->headers[i].name,
                                                             request->headers[i].value));
                replaced = true;
                break;
            }
        }
        if (!replaced)
        {
            if (base->request.header_count >= CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT)
            {
                return CIOT_ERR_OVERFLOW;
            }
            CIOT_ERR_RETURN(ciot_http_client_copy_header(&base->request.headers[base->request.header_count],
                                                         request->headers[i].name,
                                                         request->headers[i].value));
            base->request.header_count++;
        }
    }
    return CIOT_ERR_OK;
}

static ciot_err_t ciot_http_client_process_data(ciot_iface_t *iface, ciot_msg_data_t *data)
{
    CIOT_ERR_TYPE_CHECK(data->which_type, CIOT_MSG_DATA_HTTP_CLIENT_TAG);
    ciot_http_client_t self = iface->ptr;
    ciot_http_client_base_t *base = (ciot_http_client_base_t *)self;
    ciot_http_client_data_t *http_client = &data->http_client;
    switch (http_client->which_type)
    {
    case CIOT_HTTP_CLIENT_DATA_STOP_TAG:
    {
        // Stopping an active request is acked by its STOPPED event; an idle stop emits no event,
        // so Core answers it right away.
        bool was_active = base->active;
        ciot_err_t err = ciot_http_client_stop(self);
        if (err == CIOT_ERR_OK && !was_active)
        {
            base->iface.req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
        }
        return err;
    }
    case CIOT_HTTP_CLIENT_DATA_CONFIG_TAG:
        return ciot_http_client_start(self, &http_client->config);
    case CIOT_HTTP_CLIENT_DATA_REQUEST_TAG:
    {
        ciot_err_t err = ciot_http_client_process_req(self, &http_client->request);
        // SET_HEADER is synchronous and emits no event; SEND is answered by its terminal event.
        if (err == CIOT_ERR_OK &&
            http_client->request.which_type == CIOT_HTTP_CLIENT_REQ_SET_HEADER_TAG)
        {
            base->iface.req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
        }
        return err;
    }
    default:
        return CIOT_ERR_INVALID_TYPE;
    }
}

static ciot_err_t ciot_http_client_get_data(ciot_iface_t *iface, ciot_msg_data_t *data)
{
    CIOT_ERR_TYPE_CHECK(data->which_type, CIOT_MSG_DATA_GET_DATA_TAG);
    ciot_http_client_base_t *self = iface->ptr;
    ciot_data_type_t data_type = data->get_data.type;
    data->which_type = CIOT_MSG_DATA_HTTP_CLIENT_TAG;
    switch (data_type)
    {
    case CIOT_DATA_TYPE_CONFIG:
        data->http_client.which_type = CIOT_HTTP_CLIENT_DATA_CONFIG_TAG;
        data->http_client.config = self->cfg;
        break;
    case CIOT_DATA_TYPE_STATUS:
        data->http_client.which_type = CIOT_HTTP_CLIENT_DATA_STATUS_TAG;
        data->http_client.status = self->status;
        break;
    default:
        return CIOT_ERR_NOT_FOUND;
    }
    return CIOT_ERR_OK;
}

static ciot_err_t ciot_http_client_send_data(ciot_iface_t *iface, uint8_t *data, int size)
{
    CIOT_ERR_NULL_CHECK(iface);
    CIOT_ERR_NULL_CHECK(data);
    return ciot_http_client_send_bytes(iface->ptr, data, size);
}

#endif // CIOT_CONFIG_FEATURE_HTTP_CLIENT == 1
