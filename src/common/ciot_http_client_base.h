#ifndef CIOT_HTTP_CLIENT_BASE_H
#define CIOT_HTTP_CLIENT_BASE_H

#include "ciot_http_client.h"

ciot_err_t ciot_http_client_base_start(ciot_http_client_base_t *base, ciot_http_client_cfg_t *cfg);
ciot_err_t ciot_http_client_base_prepare(ciot_http_client_base_t *base,
                                          const ciot_http_client_request_t *request,
                                          bool core_request);
ciot_err_t ciot_http_client_base_append_response(ciot_http_client_base_t *base, const uint8_t *data, size_t size);
bool ciot_http_client_base_has_header(const ciot_http_client_base_t *base, const char *name);
void ciot_http_client_base_finish(ciot_http_client_base_t *base, uint16_t status_code, ciot_err_t error,
                                  bool truncated, bool complete);
void ciot_http_client_base_cancel(ciot_http_client_base_t *base);
bool ciot_http_client_base_is_current(const ciot_http_client_base_t *base, uint32_t generation);
ciot_err_t ciot_http_client_request_start(ciot_http_client_t self);
/**
 * Platform hook: true while the platform still reads the request buffers, e.g. an ESP32 worker
 * that was cancelled but has not exited yet. A new request is refused with CIOT_ERR_BUSY before
 * those buffers are overwritten.
 */
bool ciot_http_client_request_busy(ciot_http_client_t self);

#endif
