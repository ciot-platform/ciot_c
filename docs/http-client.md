# CIoT HTTP client

The HTTP client has the same asynchronous contract on Mongoose desktop targets and ESP-IDF. Higher-level protocol encoding, retries, parsing and application caching remain outside `ciot_c`.

## Example: bounded POST with custom headers

```c
static ciot_err_t http_event(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    ciot_http_client_t client = args;
    if (event->type == CIOT_EVENT_TYPE_DONE)
    {
        ciot_http_client_response_t response = {0};
        ciot_http_client_get_response(client, &response);
        CIOT_LOGI("http", "status=%u size=%u", response.status_code,
                  (unsigned)response.body_size);
    }
    else if (event->type == CIOT_EVENT_TYPE_ERROR)
    {
        ciot_http_client_status_t status;
        ciot_http_client_get_status(client, &status);
        CIOT_LOGE("http", "HTTP error=%u status=%u", status.error,
                  status.http_status);
    }
    return CIOT_ERR_OK;
}

ciot_http_client_t client = ciot_http_client_new(CIOT_HANDLE);
ciot_iface_set_event_handler((ciot_iface_t *)client, http_event, client);

ciot_http_client_cfg_t config = CIOT_HTTP_CLIENT_CFG_INIT_ZERO;
strcpy(config.url, "http://192.168.0.10:8080/device");
config.method = CIOT_HTTP_METHOD_POST;
config.transport = CIOT_HTTP_TRANSPORT_TCP;
config.timeout = 3000;
strcpy(config.content_type, "application/octet-stream");
ciot_http_client_start(client, &config);

const uint8_t body[] = {0x01, 0x02, 0x03};
const ciot_http_client_header_t headers[] = {
    {"X-Device-Id", "pd-001"},
};
const ciot_http_client_request_t request = {
    .url = config.url,
    .method = CIOT_HTTP_METHOD_POST,
    .transport = CIOT_HTTP_TRANSPORT_TCP,
    .timeout_ms = 3000,
    .body = body,
    .body_size = sizeof(body),
    .content_type = "application/octet-stream",
    .headers = headers,
    .header_count = 1,
};

ciot_err_t err = ciot_http_client_request(client, &request);
```

The request fields are copied before `ciot_http_client_request()` returns. The supplied body and header strings may therefore be released immediately.

`Content-Length` and `Transfer-Encoding` are controlled by the transport and are rejected as user-supplied headers. This guarantees one explicit non-chunked body length.

The URL goes verbatim into the request line and the Content-Type into a header, so both are validated before anything is copied: a URL with CR, LF, spaces or other control characters is rejected with `CIOT_ERR_INVALID_ARG`, and a Content-Type (request or `start()` config) with CR or LF with `CIOT_ERR_INVALID_HEADER`, like header names and values.

## Events and errors

- `DONE`: a complete HTTP response was received, including 3xx/4xx/5xx responses.
- `ERROR`: timeout, transport failure, malformed/incomplete HTTP response, or response-body truncation.
- `STOPPED`: cancellation of an active request by `ciot_http_client_stop()`.
- `MSG`: CIoT Core transport response when `send_data()` sent a serialized `ciot_msg_t`.

There is one terminal event per accepted request. `HttpClientStatus` metadata (`http_status`, `response_size`, `expected_size`, `truncated`, `complete`) always describes the current response: it is reset when a request is accepted and when `stop()` clears the response. `expected_size` is the advertised `Content-Length`, zero when the response is chunked or close-delimited.

### Errors and status

Both backends (Mongoose and ESP-IDF) report the same `error` and `http_status` in `HttpClientStatus` (and `ciot_http_client_response_t`) for each failure:

| Failure | `error` | `http_status` |
|---|---|---|
| Could not connect: refused, DNS failure, host unreachable, connect does not complete before `timeout` | `CIOT_ERR_CONNECTION` | 0 |
| Connected, no status line before `timeout` | `CIOT_ERR_TIMEOUT` | 0 |
| Connection closed (FIN or RST) before the status line, also while the request body is sent | `CIOT_ERR_CONNECTION` | 0 |
| Status line received, body incomplete: the server closed or stalled until `timeout` | `CIOT_ERR_INVALID_RESPONSE` | received status |
| Full response with any status, including 3xx/4xx/5xx (`DONE` event). Redirects are not followed. ESP-IDF exception: a 401, see below | `CIOT_ERR_OK` | received status |
| Body larger than the response buffer | `CIOT_ERR_OVERFLOW` | received status |

- `http_status` is 0 whenever no status line was received. There is no separate code for DNS failures.
- "Status line received" means the whole header block, up to the empty line that ends it: both backends read the status only then (Mongoose `MG_EV_HTTP_HDRS`, `esp_http_client` `on_headers_complete`). A response that stops inside its headers, even after a complete status line, is `CIOT_ERR_TIMEOUT` (stall) or `CIOT_ERR_CONNECTION` (close), with `http_status` 0.
- On ESP-IDF, `esp_http_client` handles a 401 itself, so it is not `DONE` as on Mongoose (which reports `DONE` with 401):
  - unsupported scheme (e.g. `Bearer`), no `WWW-Authenticate`, or Basic/Digest disabled in the sdkconfig (`CONFIG_ESP_HTTP_CLIENT_ENABLE_BASIC_AUTH`/`_DIGEST_AUTH`): `CIOT_ERR_TRANSPORT` with `http_status` 401, before the body;
  - Basic/Digest enabled, without valid credentials (`user:pass@` in the URL): the request is resent with each 401 until the retry limit (10), then `CIOT_ERR_TRANSPORT` with `http_status` 401;
  - Basic/Digest enabled, with valid credentials: the result of the authenticated retry (e.g. `DONE` with 200). The response body holds only that last request's body, not the 401 bodies before it.
- A body without `Content-Length` nor `Transfer-Encoding` ends when the server closes the connection (FIN), and is a full response (`DONE`). If it stalls until `timeout`, it is `CIOT_ERR_INVALID_RESPONSE` with the received status. On ESP-IDF, `esp_http_client` ends such a body on a read timeout and returns success, so the client takes success without `Content-Length` nor `Transfer-Encoding` as a stall (1xx, 204 and 304 have no body and stay `DONE`). If the server resets the connection (RST) instead of closing it, ESP-IDF reports `CIOT_ERR_INVALID_RESPONSE`; Mongoose cannot tell a reset from a close there and reports `DONE`. On ESP-IDF, `esp_http_client` reports such a body as incomplete; the client recognizes the clean close through `esp_tls_errors.h`, and without that header visible to the component it keeps reporting `CIOT_ERR_INVALID_RESPONSE`.
- Mongoose counts `timeout` from the start of the request (DNS and connect included): a deadline before the connection completes is `CIOT_ERR_CONNECTION`. On ESP-IDF, `timeout` bounds the TCP connect and each read or write, not the whole request: a server that keeps sending a few bytes before each `timeout` keeps the request running, with no limit. The DNS lookup is not bounded by it (lwIP `getaddrinfo`).

Through CIoT Core, `SET_HEADER` and a `STOP` with no active request are answered at once, since they emit no event; a `STOP` of an active request is answered by its `STOPPED` event, and `SEND` by its terminal event.

`ciot_http_client_get_request_id()` returns the id of the request accepted last. It changes when a request is accepted (also one sent through CIoT Core) and on `stop()`. An application that shares the client with Core keeps the id read right after `ciot_http_client_request()` and polls `ciot_http_client_get_status()` to tell its own completion apart, without depending on Core delivering the terminal event. A core transport response larger than the generic `ciot_event.raw` capacity is rejected instead of being delivered as a partial message; use the native HTTP request API for application bodies larger than a CIoT message.

## Compile-time capacities

The public buffers are independent from `CIOT_CONFIG_MSG_SIZE`:

- `CIOT_CONFIG_HTTP_CLIENT_URL_SIZE` (256 bytes)
- `CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE` (4096 bytes)
- `CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE` (4096 bytes)
- `CIOT_CONFIG_HTTP_CLIENT_HEADER_COUNT` (8)
- `CIOT_CONFIG_HTTP_CLIENT_HEADER_NAME_SIZE` (64 bytes)
- `CIOT_CONFIG_HTTP_CLIENT_HEADER_VALUE_SIZE` (256 bytes)
- `CIOT_CONFIG_HTTP_CLIENT_CONTENT_TYPE_SIZE` (96 bytes)
- `CIOT_CONFIG_HTTP_CLIENT_TIMEOUT_MS` (10000 ms)
- `CIOT_CONFIG_HTTP_CLIENT_TASK_STACK_SIZE` (8192 bytes on ESP-IDF)

The ESP-IDF stack macro is measured in bytes, as required by `xTaskCreate()` in ESP-IDF.

Each capacity is compile-time configurable. Oversized data is rejected before copying or sending.

The response capacity also bounds what is buffered while the response arrives. Mongoose buffers the whole body before it reports the message, so the client checks every read: a `Content-Length` over the capacity ends the request at the headers, and a chunked or close-delimited body ends as soon as its decoded size passes the capacity. Both end with `ERROR`/`CIOT_ERR_OVERFLOW`, `truncated` set and the first bytes kept, as on ESP-IDF. The protobuf request remains bounded by the nanopb options and is intended for CIoT iface control; larger application request bodies should use `ciot_http_client_request()` directly.

## Ownership

The client owns copied request data and the latest response buffer. `ciot_http_client_get_response()` returns a snapshot owned by the caller. The internal response is replaced by the next request or cleared by `stop()`. The ESP-IDF and Mongoose callbacks are protected by a request generation, so callbacks from cancelled or reused clients cannot complete a newer request.

On Mongoose, the connection is published on `MG_EV_OPEN`, inside `mg_http_connect()`, because `CONNECT`, `ERROR` and `CLOSE` can be emitted before it returns. Every terminal path drops the stored connection before Mongoose frees it, so `stop()` after a timeout never touches a freed connection.

On ESP-IDF, the request runs on a worker task that owns the `esp_http_client` handle. `stop()` does not call `esp_http_client_cancel_request()`, which closes and reconnects the transport and is not safe while `perform()` runs on another task: it flags the cancellation, and the worker checks the flag before creating the handle and right before `perform()`, so a request stopped before the transport starts is never sent. A request already being performed runs until it ends and its result is dropped. `timeout` bounds each read, not the request, so a body that trickles in keeps the worker busy for as long as it lasts. Until that worker exits, a new request returns `CIOT_ERR_BUSY` without touching the request buffers the worker still reads.

On ESP-IDF, the HTTP client allocates its own `ciot_iface` event buffer because terminal events are delivered from the dedicated HTTP task.
