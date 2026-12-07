/**
 * @file ciot_http_client.h
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-12-11
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#ifndef __CIOT_HTTP_CLIENT__H__
#define __CIOT_HTTP_CLIENT__H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include "ciot_types.h"
#include "ciot_iface.h"

#ifndef CIOT_CONFIG_HTTP_CLIENT_URL_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_URL_SIZE 256
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE 4096
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE 4096
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_HEADER_NAME_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_HEADER_NAME_SIZE 64
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_HEADER_VALUE_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_HEADER_VALUE_SIZE 256
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT
#define CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT 8
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_CONTENT_TYPE_SIZE
#define CIOT_CONFIG_HTTP_CLIENT_CONTENT_TYPE_SIZE 96
#endif

#ifndef CIOT_CONFIG_HTTP_CLIENT_TIMEOUT_MS
#define CIOT_CONFIG_HTTP_CLIENT_TIMEOUT_MS 10000
#endif

typedef struct ciot_http_client *ciot_http_client_t;

/**
 * @brief Additional HTTP request header.
 *
 * The strings are borrowed only during ciot_http_client_request(). They are copied into the client
 * before the call returns. Header names are case-insensitive; CR/LF injection is rejected.
 */
typedef struct ciot_http_client_header
{
    const char *name;
    const char *value;
} ciot_http_client_header_t;

typedef struct ciot_http_client_request
{
    const char *url;
    ciot_http_client_method_t method;
    ciot_http_client_transport_type_t transport;
    uint32_t timeout_ms;
    const uint8_t *body;
    size_t body_size;
    const char *content_type;
    const ciot_http_client_header_t *headers;
    size_t header_count;
} ciot_http_client_request_t;

typedef struct ciot_http_client_owned_header
{
    char name[CIOT_CONFIG_HTTP_CLIENT_HEADER_NAME_SIZE];
    char value[CIOT_CONFIG_HTTP_CLIENT_HEADER_VALUE_SIZE];
} ciot_http_client_owned_header_t;

typedef struct ciot_http_client_owned_request
{
    char url[CIOT_CONFIG_HTTP_CLIENT_URL_SIZE];
    ciot_http_client_method_t method;
    ciot_http_client_transport_type_t transport;
    uint32_t timeout_ms;
    uint8_t body[CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE];
    size_t body_size;
    char content_type[CIOT_CONFIG_HTTP_CLIENT_CONTENT_TYPE_SIZE];
    ciot_http_client_owned_header_t headers[CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT];
    size_t header_count;
} ciot_http_client_owned_request_t;

typedef struct ciot_http_client_response
{
    uint16_t status_code;
    size_t expected_size;
    size_t body_size;
    bool truncated;
    bool complete;
    ciot_err_t error;
    uint8_t body[CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE];
} ciot_http_client_response_t;

typedef struct ciot_http_client_base
{
    ciot_iface_t iface;
    ciot_http_client_cfg_t cfg;
    ciot_http_client_status_t status;
    ciot_http_client_owned_header_t default_headers[CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT];
    size_t default_header_count;
    ciot_http_client_owned_request_t request;
    ciot_http_client_response_t response;
    uint32_t generation;
    bool active;
    bool core_request;
    bool started;
} ciot_http_client_base_t;

ciot_http_client_t ciot_http_client_new(void *handle);
ciot_err_t ciot_http_client_init(ciot_http_client_t self);
ciot_err_t ciot_http_client_start(ciot_http_client_t self, ciot_http_client_cfg_t *cfg);
ciot_err_t ciot_http_client_stop(ciot_http_client_t self);
ciot_err_t ciot_http_client_process_req(ciot_http_client_t self, ciot_http_client_req_t *req);
ciot_err_t ciot_http_client_get_cfg(ciot_http_client_t self, ciot_http_client_cfg_t *cfg);
ciot_err_t ciot_http_client_get_status(ciot_http_client_t self, ciot_http_client_status_t *status);
ciot_err_t ciot_http_client_send_bytes(ciot_http_client_t self, uint8_t *data, int size);

/**
 * @brief Starts an asynchronous bounded HTTP request.
 *
 * URL, body, Content-Type and headers are copied before this function returns. The caller may
 * release them immediately. Only one request is accepted per instance; CIOT_ERR_BUSY is returned
 * while another request is active. Oversized request data is rejected with CIOT_ERR_OVERFLOW.
 *
 * A complete HTTP response, including a 4xx/5xx response, terminates with EVENT_TYPE_DONE and can
 * be read using ciot_http_client_get_response(). Timeout, transport/protocol errors and response
 * truncation terminate with EVENT_TYPE_ERROR. stop() cancels an active operation and emits STOPPED.
 * Exactly one terminal event is emitted for each accepted request.
 */
ciot_err_t ciot_http_client_request(ciot_http_client_t self, const ciot_http_client_request_t *request);
/** Adds or replaces a case-insensitive default header for subsequent requests. */
ciot_err_t ciot_http_client_set_header(ciot_http_client_t self, const char *name, const char *value);
/**
 * Returns a response snapshot. The client-owned response remains unchanged until the next request
 * or stop; the returned structure is an independent copy owned by the caller.
 */
ciot_err_t ciot_http_client_get_response(ciot_http_client_t self, ciot_http_client_response_t *response);
/**
 * Returns the id of the request accepted last. It changes when a new request is accepted (also
 * one sent through CIoT Core) and when stop() cancels, and stays the same when a request ends.
 * A caller keeps the id read right after ciot_http_client_request() to tell its own completion
 * from a later request on the same client.
 */
uint32_t ciot_http_client_get_request_id(ciot_http_client_t self);

#ifdef __cplusplus
}
#endif

#endif  //!__CIOT_HTTP_CLIENT__H__
