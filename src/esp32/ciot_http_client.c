#include "ciot_config.h"

#if CIOT_CONFIG_FEATURE_HTTP_CLIENT == 1 && defined(CIOT_PLATFORM_ESP32)

#include "ciot_http_client.h"
#include "common/ciot_http_client_base.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Tells a clean close (FIN) from a reset or a stall at the end of a close-delimited body. Without
// this header (esp-tls not visible to the component), such a body is reported as incomplete.
#if defined(__has_include)
#if __has_include("esp_tls_errors.h")
#include "esp_tls_errors.h"
#define CIOT_HTTPC_DETECT_FIN 1
#endif
#endif
#ifndef CIOT_HTTPC_DETECT_FIN
#define CIOT_HTTPC_DETECT_FIN 0
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_TASK_STACK_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_TASK_STACK_SIZE 8192
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_TASK_PRIORITY
#define CIOT_CONFIG_HTTP_CLIENT_TASK_PRIORITY 5
#endif

/*
 * Threading: the API runs on the caller's task and the request runs on a worker task.
 * lock guards worker_busy, worker_generation and cancel_requested. The esp_http_client handle
 * is owned by the worker alone and never leaves it: esp_http_client_cancel_request() closes and
 * reconnects the transport, so it is not safe from another task while perform() runs. stop()
 * only flags the cancellation; the worker checks it before any transport work and drops the
 * result. Until the worker exits, request_busy() keeps new requests out of the shared buffers.
 */
struct ciot_http_client
{
    ciot_http_client_base_t base;
    portMUX_TYPE lock;
    uint32_t worker_generation;
    bool worker_busy;
    bool cancel_requested;
    // Response framing of the current hop, written and read by the worker only (the event
    // handler runs inside perform()).
    bool resp_has_length;
    bool resp_has_encoding;
    bool resp_closed_by_fin;
    // Request phase of the current hop: the request headers were sent, and the response
    // (headers, body or redirect) started. A failure between both is the request body upload.
    bool req_headers_sent;
    bool resp_started;
};

static void ciot_httpc_task(void *args);
static esp_err_t ciot_httpc_event_handler(esp_http_client_event_t *event);
static esp_http_client_method_t ciot_httpc_method(ciot_http_client_method_t method);
static ciot_err_t ciot_httpc_error_from_esp(esp_err_t error);
static ciot_err_t ciot_httpc_result_error(esp_err_t result, uint16_t http_status, bool truncated,
                                          bool complete);
static bool ciot_http_client_close_delimited_end(ciot_http_client_t self, esp_err_t result, uint16_t http_status);
static bool ciot_http_client_close_delimited_stall(ciot_http_client_t self, esp_err_t result, uint16_t http_status);
static bool ciot_http_client_upload_failed(ciot_http_client_t self, esp_err_t result);
static void ciot_http_client_worker_finish(ciot_http_client_t self, esp_http_client_handle_t handle,
                                          uint32_t generation, uint16_t status, ciot_err_t error,
                                          bool truncated, bool complete);
static bool ciot_http_client_worker_cancelled(ciot_http_client_t self, uint32_t generation);

ciot_http_client_t ciot_http_client_new(void *handle)
{
    (void)handle;
    ciot_http_client_t self = calloc(1, sizeof(struct ciot_http_client));
    if (self == NULL)
    {
        return NULL;
    }
    ciot_http_client_init(self);
    portMUX_INITIALIZE(&self->lock);
    if (ciot_iface_alloc_event_buf(&self->base.iface) != CIOT_ERR_OK)
    {
        free(self);
        return NULL;
    }
    return self;
}

ciot_err_t ciot_http_client_start(ciot_http_client_t self, ciot_http_client_cfg_t *cfg)
{
    return ciot_http_client_base_start((ciot_http_client_base_t *)self, cfg);
}

ciot_err_t ciot_http_client_stop(ciot_http_client_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    taskENTER_CRITICAL(&self->lock);
    if (self->worker_busy)
    {
        self->cancel_requested = true;
    }
    taskEXIT_CRITICAL(&self->lock);
    ciot_http_client_base_cancel(&self->base);
    self->base.started = false;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_client_request_start(ciot_http_client_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    if (ciot_httpc_method(self->base.request.method) == HTTP_METHOD_MAX)
    {
        return CIOT_ERR_NOT_SUPPORTED;
    }

    taskENTER_CRITICAL(&self->lock);
    if (self->worker_busy)
    {
        taskEXIT_CRITICAL(&self->lock);
        return CIOT_ERR_BUSY;
    }
    self->worker_busy = true;
    self->cancel_requested = false;
    self->worker_generation = self->base.generation;
    taskEXIT_CRITICAL(&self->lock);

    BaseType_t result = xTaskCreate(ciot_httpc_task, "ciot_http",
                                    CIOT_CONFIG_HTTP_CLIENT_TASK_STACK_SIZE,
                                    self, CIOT_CONFIG_HTTP_CLIENT_TASK_PRIORITY, NULL);
    if (result != pdPASS)
    {
        taskENTER_CRITICAL(&self->lock);
        self->worker_busy = false;
        taskEXIT_CRITICAL(&self->lock);
        return CIOT_ERR_NO_MEMORY;
    }
    return CIOT_ERR_OK;
}

bool ciot_http_client_request_busy(ciot_http_client_t self)
{
    taskENTER_CRITICAL(&self->lock);
    bool busy = self->worker_busy;
    taskEXIT_CRITICAL(&self->lock);
    return busy;
}

static bool ciot_http_client_worker_cancelled(ciot_http_client_t self, uint32_t generation)
{
    taskENTER_CRITICAL(&self->lock);
    bool cancelled = self->cancel_requested;
    taskEXIT_CRITICAL(&self->lock);
    return cancelled || !ciot_http_client_base_is_current(&self->base, generation);
}

static void ciot_httpc_task(void *args)
{
    ciot_http_client_t self = args;
    taskENTER_CRITICAL(&self->lock);
    const uint32_t generation = self->worker_generation;
    taskEXIT_CRITICAL(&self->lock);
    esp_http_client_handle_t handle = NULL;
    if (ciot_http_client_worker_cancelled(self, generation))
    {
        ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_OK, false, false);
        goto exit;
    }

    esp_http_client_config_t config = {
        .url = self->base.request.url,
        .method = ciot_httpc_method(self->base.request.method),
        .event_handler = ciot_httpc_event_handler,
        .user_data = self,
        .timeout_ms = (int)self->base.request.timeout_ms,
        // A 3xx is the response (DONE with its status), as on Mongoose: no request is sent to
        // another host behind the application's back.
        .disable_auto_redirect = true,
    };

    handle = esp_http_client_init(&config);
    if (handle == NULL)
    {
        ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_NO_MEMORY, false, false);
        goto exit;
    }

    for (size_t i = 0; i < self->base.request.header_count; i++)
    {
        if (esp_http_client_set_header(handle,
                                       self->base.request.headers[i].name,
                                       self->base.request.headers[i].value) != ESP_OK)
        {
            ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_INVALID_HEADER, false, false);
            goto exit;
        }
    }

    if (self->base.request.content_type[0] != '\0' &&
        !ciot_http_client_base_has_header(&self->base, "Content-Type"))
    {
        if (esp_http_client_set_header(handle, "Content-Type", self->base.request.content_type) != ESP_OK)
        {
            ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_INVALID_HEADER, false, false);
            goto exit;
        }
    }
    else if (self->base.request.body_size > 0 &&
             !ciot_http_client_base_has_header(&self->base, "Content-Type"))
    {
        if (esp_http_client_set_header(handle, "Content-Type", "application/octet-stream") != ESP_OK)
        {
            ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_INVALID_HEADER, false, false);
            goto exit;
        }
    }

    if (!ciot_http_client_base_has_header(&self->base, "Content-Length"))
    {
        char content_length[24];
        snprintf(content_length, sizeof(content_length), "%lu", (unsigned long)self->base.request.body_size);
        if (esp_http_client_set_header(handle, "Content-Length", content_length) != ESP_OK)
        {
            ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_INVALID_HEADER, false, false);
            goto exit;
        }
    }
    if (self->base.request.body_size > 0)
    {
        esp_err_t post_err = esp_http_client_set_post_field(handle,
                                                            (const char *)self->base.request.body,
                                                            (int)self->base.request.body_size);
        if (post_err != ESP_OK)
        {
            ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_FAIL, false, false);
            goto exit;
        }
    }

    // Last check before the transport is touched: a request stopped until here is never sent.
    if (ciot_http_client_worker_cancelled(self, generation))
    {
        ciot_http_client_worker_finish(self, handle, generation, 0, CIOT_ERR_OK, false, false);
        goto exit;
    }

    self->resp_has_length = false;
    self->resp_has_encoding = false;
    self->resp_closed_by_fin = false;
    self->req_headers_sent = false;
    self->resp_started = false;
    esp_err_t result = esp_http_client_perform(handle);
    // esp_http_client sets the status to -1 before it reads the headers: below 100 means no
    // status line was received.
    int status = esp_http_client_get_status_code(handle);
    uint16_t http_status = status >= 100 && status <= UINT16_MAX ? (uint16_t)status : 0;
    int64_t expected = esp_http_client_get_content_length(handle);
    if (expected >= 0 && expected <= UINT32_MAX)
    {
        self->base.response.expected_size = (size_t)expected;
    }
    bool truncated = self->base.response.truncated;
    bool complete = !truncated &&
                    ((result == ESP_OK && !ciot_http_client_close_delimited_stall(self, result, http_status)) ||
                     ciot_http_client_close_delimited_end(self, result, http_status));
    ciot_err_t error = ciot_http_client_upload_failed(self, result)
                           ? CIOT_ERR_CONNECTION
                           : ciot_httpc_result_error(result, http_status, truncated, complete);
    if (error == CIOT_ERR_CONNECTION || error == CIOT_ERR_TIMEOUT)
    {
        // No response on this connection. A status kept from an earlier hop (an authentication
        // retry after a 401) is not it.
        http_status = 0;
    }
    ciot_http_client_worker_finish(self, handle, generation, http_status, error, truncated, complete);
 exit:
    vTaskDelete(NULL);
}

static void ciot_http_client_worker_finish(ciot_http_client_t self, esp_http_client_handle_t handle,
                                          uint32_t generation, uint16_t status, ciot_err_t error,
                                          bool truncated, bool complete)
{
    if (handle != NULL)
    {
        esp_http_client_cleanup(handle);
    }
    // Released before the terminal event, so its handler can start the next request. A cancelled
    // worker publishes nothing.
    bool publish = !ciot_http_client_worker_cancelled(self, generation);
    taskENTER_CRITICAL(&self->lock);
    self->worker_busy = false;
    self->cancel_requested = false;
    taskEXIT_CRITICAL(&self->lock);
    if (publish)
    {
        ciot_http_client_base_finish(&self->base, status, error, truncated, complete);
    }
}

static esp_err_t ciot_httpc_event_handler(esp_http_client_event_t *event)
{
    ciot_http_client_t self = (ciot_http_client_t)event->user_data;
    if (self == NULL)
    {
        return ESP_OK;
    }
    taskENTER_CRITICAL(&self->lock);
    uint32_t generation = self->worker_generation;
    taskEXIT_CRITICAL(&self->lock);
    if (ciot_http_client_worker_cancelled(self, generation))
    {
        return ESP_OK;
    }

    switch (event->event_id)
    {
    case HTTP_EVENT_ON_CONNECTED:
        self->base.status.state = CIOT_HTTP_CLIENT_STATE_CONNECTED;
        break;
    case HTTP_EVENT_ON_DATA:
        self->resp_started = true;
        if (event->data != NULL && event->data_len > 0)
        {
            ciot_http_client_base_append_response(&self->base,
                                                  (const uint8_t *)event->data,
                                                  (size_t)event->data_len);
        }
        break;
    case HTTP_EVENT_HEADERS_SENT:
        // A new hop (a Basic/Digest retry after a 401): its response starts over, so the result
        // holds only the last hop's body, not the 401 bodies read before it.
        self->resp_has_length = false;
        self->resp_has_encoding = false;
        self->resp_closed_by_fin = false;
        self->req_headers_sent = true;
        self->resp_started = false;
        self->base.response.body_size = 0;
        self->base.response.truncated = false;
        break;
    case HTTP_EVENT_ON_HEADER:
        self->resp_started = true;
        if (event->header_key != NULL)
        {
            self->resp_has_length |= strcasecmp(event->header_key, "Content-Length") == 0;
            self->resp_has_encoding |= strcasecmp(event->header_key, "Transfer-Encoding") == 0;
        }
        break;
    case HTTP_EVENT_REDIRECT:
    case HTTP_EVENT_ON_FINISH:
        self->resp_started = true;
        break;
    case HTTP_EVENT_ERROR:
        self->base.status.state = CIOT_HTTP_CLIENT_STATE_ERROR;
#if CIOT_HTTPC_DETECT_FIN
        if (event->data != NULL)
        {
            const esp_tls_last_error_t *tls_error = (const esp_tls_last_error_t *)event->data;
            self->resp_closed_by_fin = tls_error->last_error == ESP_ERR_ESP_TLS_TCP_CLOSED_FIN;
        }
#endif
        break;
    default:
        break;
    }
    return ESP_OK;
}

static esp_http_client_method_t ciot_httpc_method(ciot_http_client_method_t method)
{
    switch (method)
    {
    case CIOT_HTTP_METHOD_GET: return HTTP_METHOD_GET;
    case CIOT_HTTP_METHOD_POST: return HTTP_METHOD_POST;
    case CIOT_HTTP_METHOD_PUT: return HTTP_METHOD_PUT;
    case CIOT_HTTP_METHOD_PATCH: return HTTP_METHOD_PATCH;
    case CIOT_HTTP_METHOD_DELETE: return HTTP_METHOD_DELETE;
    default: return HTTP_METHOD_MAX;
    }
}

/**
 * True when perform() failed only because a body without Content-Length nor Transfer-Encoding
 * ended with a clean close. HTTP/1.1 ends such a body on close, but esp_http_client reads it as
 * chunked and reports the FIN as ESP_ERR_HTTP_INCOMPLETE_DATA; the body was already delivered.
 * A reset or a stall there is still an incomplete body.
 */
static bool ciot_http_client_close_delimited_end(ciot_http_client_t self, esp_err_t result, uint16_t http_status)
{
    return result == ESP_ERR_HTTP_INCOMPLETE_DATA && http_status != 0 && !self->resp_has_length &&
           !self->resp_has_encoding && self->resp_closed_by_fin;
}

/**
 * True when perform() returned ESP_OK for a body without Content-Length nor Transfer-Encoding
 * that the server never closed. esp_http_client reports the close as an error (see
 * ciot_http_client_close_delimited_end()), but a read timeout feeds zero bytes to its parser, which
 * takes it as the end of the body: the body is then partial. 1xx, 204 and 304 have no body.
 */
static bool ciot_http_client_close_delimited_stall(ciot_http_client_t self, esp_err_t result, uint16_t http_status)
{
    return result == ESP_OK && http_status >= 200 && http_status != 204 && http_status != 304 &&
           !self->resp_has_length && !self->resp_has_encoding;
}

/**
 * True when writing the request body failed after the request headers were sent, before any
 * response. esp_http_client_send_post_data() returns the negative transport result there (e.g.
 * ESP_FAIL after a reset) instead of ESP_ERR_HTTP_WRITE_DATA. Every esp_http_client error after
 * the response started is a positive ESP_ERR_* code or follows a response header.
 */
static bool ciot_http_client_upload_failed(ciot_http_client_t self, esp_err_t result)
{
    return result < 0 && self->req_headers_sent && !self->resp_started;
}

/**
 * Error of a finished perform(), per the contract in docs/http-client.md: a failure after the
 * status line is an incomplete body (INVALID_RESPONSE, status kept); before it, a connection
 * failure or a timeout.
 */
static ciot_err_t ciot_httpc_result_error(esp_err_t result, uint16_t http_status, bool truncated,
                                          bool complete)
{
    if (truncated)
    {
        return CIOT_ERR_OVERFLOW;
    }
    if (complete)
    {
        return CIOT_ERR_OK;
    }
    // Only the body phase of perform() returns these after the headers of this hop were parsed
    // (ESP_OK: a close-delimited body that stalled).
    if (http_status != 0 &&
        (result == ESP_OK || result == ESP_ERR_HTTP_READ_TIMEOUT ||
         result == ESP_ERR_HTTP_CONNECTION_CLOSED || result == ESP_ERR_HTTP_INCOMPLETE_DATA))
    {
        return CIOT_ERR_INVALID_RESPONSE;
    }
    return ciot_httpc_error_from_esp(result);
}

static ciot_err_t ciot_httpc_error_from_esp(esp_err_t error)
{
    // Connected, no status line before the timeout.
    if (error == ESP_ERR_TIMEOUT || error == ESP_ERR_HTTP_READ_TIMEOUT || error == ESP_ERR_HTTP_EAGAIN)
    {
        return CIOT_ERR_TIMEOUT;
    }
    if (error == ESP_ERR_HTTP_INCOMPLETE_DATA)
    {
        return CIOT_ERR_INVALID_RESPONSE;
    }
    // Could not connect (refused, DNS, unreachable, connect timeout), or the connection was
    // closed or reset before the status line (FETCH_HEADER, WRITE_DATA).
    if (error == ESP_ERR_HTTP_CONNECT || error == ESP_ERR_HTTP_CONNECTING ||
        error == ESP_ERR_HTTP_CONNECTION_CLOSED || error == ESP_ERR_HTTP_FETCH_HEADER ||
        error == ESP_ERR_HTTP_WRITE_DATA || error == ESP_ERR_HTTP_INVALID_TRANSPORT)
    {
        return CIOT_ERR_CONNECTION;
    }
    return CIOT_ERR_TRANSPORT;
}

#endif // CIOT_CONFIG_FEATURE_HTTP_CLIENT && CIOT_PLATFORM_ESP32
