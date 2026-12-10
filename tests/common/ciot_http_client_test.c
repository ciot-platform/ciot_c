#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"
#include "ciot_http_client.h"
#include "mongoose.h"

static struct mg_mgr g_mgr;
static struct mg_connection *g_server;
static ciot_http_client_t g_client;
static ciot_event_t g_terminal_event;
static int g_terminal_count;
static bool g_saw_custom_header;
static bool g_saw_content_length;
static char g_received_method[16];
static uint8_t g_received_body[256];
static size_t g_received_size;
static uint16_t g_port = 18888;
static char g_base_url[64];

static ciot_err_t client_event_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)args;
    if (event->type == CIOT_EVENT_TYPE_DONE || event->type == CIOT_EVENT_TYPE_ERROR ||
        event->type == CIOT_EVENT_TYPE_STOPPED)
    {
        g_terminal_event = *event;
        g_terminal_count++;
    }
    return CIOT_ERR_OK;
}

static void server_reset(struct mg_connection *connection)
{
    // A zero linger turns the close into a reset (RST).
    struct linger linger = {1, 0};
#ifdef _WIN32
    setsockopt((SOCKET)(size_t)connection->fd, SOL_SOCKET, SO_LINGER, (const char *)&linger, sizeof(linger));
#else
    setsockopt((int)(size_t)connection->fd, SOL_SOCKET, SO_LINGER, &linger, sizeof(linger));
#endif
    connection->is_closing = 1;
}

static void server_handler(struct mg_connection *connection, int event, void *event_data)
{
    if (event == MG_EV_HTTP_HDRS &&
        mg_match(((struct mg_http_message *)event_data)->uri, mg_str("/upload-reset"), NULL))
    {
        // Resets as soon as the request headers arrive, while the request body may still be sent.
        server_reset(connection);
        return;
    }
    if (event != MG_EV_HTTP_MSG || connection->data[0] == 'S')
    {
        // 'S': a stalled response is being sent, see /close-delimited-stall.
        return;
    }
    struct mg_http_message *message = event_data;
    struct mg_str *header = mg_http_get_header(message, "X-Test");
    g_saw_custom_header = header != NULL && mg_strcmp(*header, mg_str("yes")) == 0;
    header = mg_http_get_header(message, "Content-Length");
    g_saw_content_length = header != NULL && header->len > 0;
    memset(g_received_method, 0, sizeof(g_received_method));
    size_t method_size = message->method.len < sizeof(g_received_method) - 1
                             ? message->method.len
                             : sizeof(g_received_method) - 1;
    memcpy(g_received_method, message->method.buf, method_size);
    g_received_size = message->body.len < sizeof(g_received_body) ? message->body.len : sizeof(g_received_body);
    memcpy(g_received_body, message->body.buf, g_received_size);

    if (mg_match(message->uri, mg_str("/timeout"), NULL))
    {
        return;
    }
    if (mg_match(message->uri, mg_str("/drop"), NULL))
    {
        // Closes (FIN) before any byte of the response.
        connection->is_closing = 1;
        return;
    }
    if (mg_match(message->uri, mg_str("/reset"), NULL))
    {
        // Resets (RST) before any byte of the response.
        server_reset(connection);
        return;
    }
    if (mg_match(message->uri, mg_str("/short"), NULL))
    {
        // Advertises 10 bytes, sends 3 and closes.
        mg_printf(connection, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\nConnection: close\r\n\r\nabc");
        connection->is_resp = 0;
        connection->is_draining = 1;
        return;
    }
    if (mg_match(message->uri, mg_str("/stall"), NULL))
    {
        // Advertises 10 bytes, sends 3 and keeps the connection open.
        mg_printf(connection, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc");
        connection->is_resp = 0;
        return;
    }
    if (mg_match(message->uri, mg_str("/close-delimited"), NULL))
    {
        // No Content-Length nor chunked: the body ends when the server closes.
        mg_printf(connection, "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nhello");
        connection->is_resp = 0;
        connection->is_draining = 1;
        return;
    }
    if (mg_match(message->uri, mg_str("/close-delimited-stall"), NULL))
    {
        // No Content-Length nor chunked: sends part of the body and keeps the connection open.
        // The Mongoose client answers each read of such a response with a 411 (mongoose #2593),
        // which this server would parse as a new request: those are not answered.
        mg_printf(connection, "HTTP/1.1 200 OK\r\n\r\nhel");
        connection->is_resp = 0;
        connection->data[0] = 'S';
        return;
    }
    if (mg_match(message->uri, mg_str("/partial-headers"), NULL))
    {
        // A status line and part of the headers, without the blank line that ends them; stalls.
        mg_printf(connection, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n");
        connection->is_resp = 0;
        return;
    }
    if (mg_match(message->uri, mg_str("/partial-headers-drop"), NULL))
    {
        // The same partial header block, then a close (FIN).
        mg_printf(connection, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n");
        connection->is_resp = 0;
        connection->is_draining = 1;
        return;
    }
    if (mg_match(message->uri, mg_str("/unavailable"), NULL))
    {
        mg_http_reply(connection, 503, "Content-Type: text/plain\r\n", "busy");
        return;
    }
    if (mg_match(message->uri, mg_str("/error"), NULL))
    {
        mg_http_reply(connection, 404, "Content-Type: text/plain\r\n", "missing");
        return;
    }
    if (mg_match(message->uri, mg_str("/chunked"), NULL))
    {
        mg_printf(connection, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
        mg_http_printf_chunk(connection, "ok");
        mg_http_printf_chunk(connection, "");
        return;
    }
    if (mg_match(message->uri, mg_str("/chunked-large"), NULL))
    {
        static char chunk[513];
        memset(chunk, 'x', sizeof(chunk) - 1);
        chunk[sizeof(chunk) - 1] = '\0';
        mg_printf(connection, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
        for (size_t sent = 0; sent <= CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE; sent += sizeof(chunk) - 1)
        {
            mg_http_printf_chunk(connection, "%s", chunk);
        }
        mg_http_printf_chunk(connection, "");
        return;
    }
    if (mg_match(message->uri, mg_str("/large"), NULL))
    {
        static uint8_t body[CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE + 1];
        memset(body, 'x', sizeof(body));
        mg_printf(connection,
                  "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                  "Content-Length: %lu\r\nConnection: close\r\n\r\n",
                  (unsigned long)sizeof(body));
        mg_send(connection, body, sizeof(body));
        connection->is_resp = 0;
        connection->is_draining = 1;
        return;
    }
    mg_http_reply(connection, 200, "Content-Type: application/octet-stream\r\n", "ok");
}

static void http_client_setup(void)
{
    mg_mgr_init(&g_mgr);
    g_port++;
    snprintf(g_base_url, sizeof(g_base_url), "http://127.0.0.1:%u", g_port);
    g_server = mg_http_listen(&g_mgr, g_base_url, server_handler, NULL);
    TEST_ASSERT_NOT_NULL(g_server);
    g_client = ciot_http_client_new(&g_mgr);
    TEST_ASSERT_NOT_NULL(g_client);
    ciot_iface_set_event_handler((ciot_iface_t *)g_client, client_event_handler, NULL);

    ciot_http_client_cfg_t cfg = CIOT_HTTP_CLIENT_CFG_INIT_ZERO;
    strcpy(cfg.url, "http://127.0.0.1:18888/ok");
    cfg.method = CIOT_HTTP_METHOD_POST;
    cfg.transport = CIOT_HTTP_TRANSPORT_TCP;
    cfg.timeout = 1000;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_start(g_client, &cfg));
    g_terminal_count = 0;
    memset(&g_terminal_event, 0, sizeof(g_terminal_event));
    memset(g_received_body, 0, sizeof(g_received_body));
    g_received_size = 0;
    g_saw_custom_header = false;
    g_saw_content_length = false;
}

static void http_client_teardown(void)
{
    ciot_http_client_stop(g_client);
    for (int i = 0; i < 10; i++)
    {
        mg_mgr_poll(&g_mgr, 1);
    }
    mg_mgr_free(&g_mgr);
    g_client = NULL;
    g_server = NULL;
}

static bool wait_terminal(size_t timeout_ms)
{
    for (size_t elapsed = 0; elapsed < timeout_ms && g_terminal_count == 0; elapsed += 2)
    {
        mg_mgr_poll(&g_mgr, 2);
    }
    return g_terminal_count > 0;
}

void test_ciot_http_client_post_with_headers(void)
{
    http_client_setup();
    const ciot_http_client_header_t headers[] = {{"X-Test", "yes"}};
    const uint8_t body[] = {0, 1, 2, 3};
    char url[80];
    snprintf(url, sizeof(url), "%s/ok", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_POST,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
        .body = body,
        .body_size = sizeof(body),
        .content_type = "application/octet-stream",
        .headers = headers,
        .header_count = 1,
    };

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    ciot_http_client_response_t response;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_response(g_client, &response));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, response.error);
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    TEST_ASSERT_TRUE(g_saw_custom_header);
    TEST_ASSERT_TRUE(g_saw_content_length);
    TEST_ASSERT_EQUAL_STRING("POST", g_received_method);
    TEST_ASSERT_EQUAL_UINT32(sizeof(body), g_received_size);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(body, g_received_body, sizeof(body));
    TEST_ASSERT_EQUAL_UINT16(200, response.status_code);
    TEST_ASSERT_TRUE(response.complete);
    TEST_ASSERT_FALSE(response.truncated);
    TEST_ASSERT_EQUAL_MEMORY("ok", response.body, 2);
    http_client_teardown();
}

void test_ciot_http_client_non_2xx_and_reuse(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/error", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);

    ciot_http_client_response_t response;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_response(g_client, &response));
    TEST_ASSERT_EQUAL_UINT16(404, response.status_code);
    TEST_ASSERT_EQUAL_MEMORY("missing", response.body, 7);

    g_terminal_count = 0;
    snprintf(url, sizeof(url), "%s/ok", g_base_url);
    request.url = url;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, response.error);
    http_client_teardown();
}

void test_ciot_http_client_truncation_and_reuse(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/large", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(2000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_ERROR, g_terminal_event.type);

    ciot_http_client_response_t response;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_response(g_client, &response));
    TEST_ASSERT_TRUE(response.truncated);
    TEST_ASSERT_FALSE(response.complete);
    TEST_ASSERT_EQUAL(CIOT_ERR_OVERFLOW, response.error);
    TEST_ASSERT_EQUAL_UINT16(200, response.status_code);
    ciot_http_client_status_t status;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    TEST_ASSERT_EQUAL(CIOT_ERR_OVERFLOW, status.error);
    TEST_ASSERT_EQUAL_UINT32(200, status.http_status);

    g_terminal_count = 0;
    snprintf(url, sizeof(url), "%s/ok", g_base_url);
    request.url = url;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    http_client_teardown();
}

void test_ciot_http_client_timeout_and_limits(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/timeout", g_base_url);
    TEST_ASSERT_EQUAL(CIOT_ERR_INVALID_HEADER,
                      ciot_http_client_set_header(g_client, "Content-Length", "999"));
    TEST_ASSERT_EQUAL(CIOT_ERR_INVALID_HEADER,
                      ciot_http_client_set_header(g_client, "transfer-encoding", "chunked"));
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 50,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(500));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_ERROR, g_terminal_event.type);

    ciot_http_client_status_t status;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    TEST_ASSERT_EQUAL(CIOT_ERR_TIMEOUT, status.error);
    TEST_ASSERT_EQUAL(CIOT_HTTP_CLIENT_STATE_TIMEOUT, status.state);
    TEST_ASSERT_EQUAL_UINT32(0, status.http_status);

    uint8_t oversized[CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE + 1] = {0};
    request.url = "http://127.0.0.1:18888/ok";
    request.body = oversized;
    request.body_size = sizeof(oversized);
    TEST_ASSERT_EQUAL(CIOT_ERR_OVERFLOW, ciot_http_client_request(g_client, &request));

    // stop() after a timeout must not touch the connection Mongoose already freed.
    g_terminal_count = 0;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_stop(g_client));
    TEST_ASSERT_EQUAL(0, g_terminal_count);
    http_client_teardown();
}

void test_ciot_http_client_rejects_crlf_injection(void)
{
    http_client_setup();
    char url[96];
    snprintf(url, sizeof(url), "%s/ok\r\nX-Injected: 1", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_INVALID_ARG, ciot_http_client_request(g_client, &request));

    snprintf(url, sizeof(url), "%s/ok", g_base_url);
    request.content_type = "application/octet-stream\r\nContent-Length: 0";
    TEST_ASSERT_EQUAL(CIOT_ERR_INVALID_HEADER, ciot_http_client_request(g_client, &request));

    ciot_http_client_cfg_t cfg = CIOT_HTTP_CLIENT_CFG_INIT_ZERO;
    strcpy(cfg.url, url);
    strcpy(cfg.content_type, "text/plain\r\nX-Injected: 1");
    TEST_ASSERT_EQUAL(CIOT_ERR_INVALID_HEADER, ciot_http_client_start(g_client, &cfg));
    TEST_ASSERT_EQUAL(0, g_terminal_count);

    // The client is still usable after the rejected requests.
    request.content_type = NULL;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    http_client_teardown();
}

void test_ciot_http_client_chunked_response(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/chunked", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);

    ciot_http_client_response_t response;
    ciot_http_client_status_t status;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_response(g_client, &response));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    TEST_ASSERT_EQUAL_UINT32(2, response.body_size);
    TEST_ASSERT_EQUAL_MEMORY("ok", response.body, 2);
    // No Content-Length: the advertised size is unknown.
    TEST_ASSERT_EQUAL_UINT32(0, response.expected_size);
    TEST_ASSERT_EQUAL_UINT32(0, status.expected_size);
    TEST_ASSERT_EQUAL_UINT32(2, status.response_size);
    http_client_teardown();
}

void test_ciot_http_client_chunked_overflow(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/chunked-large", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(2000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_ERROR, g_terminal_event.type);

    ciot_http_client_response_t response;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_response(g_client, &response));
    TEST_ASSERT_EQUAL(CIOT_ERR_OVERFLOW, response.error);
    TEST_ASSERT_TRUE(response.truncated);
    TEST_ASSERT_FALSE(response.complete);
    TEST_ASSERT_EQUAL_UINT16(200, response.status_code);
    TEST_ASSERT_EQUAL_UINT32(CIOT_CONFIG_HTTP_CLIENT_RESPONSE_BODY_SIZE, response.body_size);
    TEST_ASSERT_EQUAL_UINT8('x', response.body[0]);
    TEST_ASSERT_EQUAL_UINT8('x', response.body[response.body_size - 1]);
    http_client_teardown();
}

void test_ciot_http_client_status_metadata_reset(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/ok", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
    };
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(1000));
    ciot_http_client_status_t status;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    TEST_ASSERT_EQUAL_UINT32(200, status.http_status);
    TEST_ASSERT_TRUE(status.complete);

    uint32_t first_id = ciot_http_client_get_request_id(g_client);

    // A new request starts with clean metadata and a new id.
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    uint32_t second_id = ciot_http_client_get_request_id(g_client);
    TEST_ASSERT_NOT_EQUAL(first_id, second_id);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    TEST_ASSERT_EQUAL(CIOT_HTTP_CLIENT_STATE_CONNECTING, status.state);
    TEST_ASSERT_EQUAL_UINT32(0, status.http_status);
    TEST_ASSERT_EQUAL_UINT32(0, status.response_size);
    TEST_ASSERT_FALSE(status.complete);

    g_terminal_count = 0;
    TEST_ASSERT_TRUE(wait_terminal(1000));
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    // The id stays the same when the request ends.
    TEST_ASSERT_EQUAL_UINT32(second_id, ciot_http_client_get_request_id(g_client));

    // stop() clears the response and its metadata together, and changes the id.
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_stop(g_client));
    TEST_ASSERT_NOT_EQUAL(second_id, ciot_http_client_get_request_id(g_client));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    TEST_ASSERT_EQUAL(CIOT_HTTP_CLIENT_STATE_IDLE, status.state);
    TEST_ASSERT_EQUAL_UINT32(0, status.http_status);
    TEST_ASSERT_EQUAL_UINT32(0, status.response_size);
    TEST_ASSERT_FALSE(status.complete);
    http_client_teardown();
}

/**
 * Sends a GET to url and waits for its terminal event. Returns the status the client reports.
 */
static ciot_http_client_status_t request_and_wait(const char *url, uint32_t timeout_ms, size_t wait_ms)
{
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_GET,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = timeout_ms,
    };
    g_terminal_count = 0;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(wait_ms));
    TEST_ASSERT_EQUAL(1, g_terminal_count);
    ciot_http_client_status_t status;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    return status;
}

static void assert_error_status(ciot_err_t error, uint32_t http_status, const ciot_http_client_status_t *status)
{
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_ERROR, g_terminal_event.type);
    TEST_ASSERT_EQUAL(error, status->error);
    TEST_ASSERT_EQUAL_UINT32(http_status, status->http_status);
    TEST_ASSERT_FALSE(status->complete);
}

// Contract row: could not connect (refused).
void test_ciot_http_client_refused_is_connection(void)
{
    http_client_setup();
    // Nothing listens on the next port. Windows retries a refused SYN for about 2 s, so the
    // deadline may come first: it must still be a connection failure, not a timeout.
    char url[80];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/ok", (unsigned)(g_port + 1000));
    ciot_http_client_status_t status = request_and_wait(url, 500, 4000);
    assert_error_status(CIOT_ERR_CONNECTION, 0, &status);
    http_client_teardown();
}

// Contract row: could not connect (DNS failure or no DNS answer before the deadline).
void test_ciot_http_client_dns_failure_is_connection(void)
{
    http_client_setup();
    ciot_http_client_status_t status = request_and_wait("http://ciot-http-test.invalid:8080/ok", 500, 5000);
    assert_error_status(CIOT_ERR_CONNECTION, 0, &status);
    http_client_teardown();
}

// Contract row: connection closed (FIN) before the status line.
void test_ciot_http_client_drop_before_response_is_connection(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/drop", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 1000, 2000);
    assert_error_status(CIOT_ERR_CONNECTION, 0, &status);
    http_client_teardown();
}

// Contract row: connection reset (RST) before the status line.
void test_ciot_http_client_reset_before_response_is_connection(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/reset", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 1000, 2000);
    assert_error_status(CIOT_ERR_CONNECTION, 0, &status);
    http_client_teardown();
}

// Contract row: status line received, body shorter than Content-Length, then close.
void test_ciot_http_client_short_body_keeps_status(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/short", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 1000, 2000);
    assert_error_status(CIOT_ERR_INVALID_RESPONSE, 200, &status);
    TEST_ASSERT_EQUAL_UINT32(10, status.expected_size);
    http_client_teardown();
}

// Contract row: status line received, the server stalls in the middle of the body.
void test_ciot_http_client_stalled_body_keeps_status(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/stall", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 200, 2000);
    assert_error_status(CIOT_ERR_INVALID_RESPONSE, 200, &status);
    TEST_ASSERT_EQUAL(CIOT_HTTP_CLIENT_STATE_ERROR, status.state);
    http_client_teardown();
}

// Contract row: full response with an error status is DONE with that status.
void test_ciot_http_client_503_is_done(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/unavailable", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 1000, 2000);
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, status.error);
    TEST_ASSERT_EQUAL_UINT32(503, status.http_status);
    TEST_ASSERT_TRUE(status.complete);
    http_client_teardown();
}

// A body without Content-Length that ends on close is a full response.
void test_ciot_http_client_close_delimited_body_is_done(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/close-delimited", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 1000, 2000);
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_terminal_event.type);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, status.error);
    TEST_ASSERT_EQUAL_UINT32(200, status.http_status);
    TEST_ASSERT_EQUAL_UINT32(5, status.response_size);
    TEST_ASSERT_EQUAL_UINT32(0, status.expected_size);
    TEST_ASSERT_TRUE(status.complete);
    http_client_teardown();
}

// Contract row: status line received, body incomplete. A close-delimited body that stalls is
// partial, not a full response (on ESP-IDF, perform() returns ESP_OK on that read timeout).
void test_ciot_http_client_close_delimited_stall_keeps_status(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/close-delimited-stall", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 200, 2000);
    assert_error_status(CIOT_ERR_INVALID_RESPONSE, 200, &status);
    TEST_ASSERT_EQUAL_UINT32(0, status.expected_size);
    http_client_teardown();
}

// Boundary of the contract: the status line counts as received only with the whole header block,
// as on ESP-IDF. A partial header block that stalls is a timeout, and one that is closed is a
// connection failure, both with http_status 0.
void test_ciot_http_client_partial_headers_have_no_status(void)
{
    http_client_setup();
    char url[80];
    snprintf(url, sizeof(url), "%s/partial-headers", g_base_url);
    ciot_http_client_status_t status = request_and_wait(url, 200, 2000);
    assert_error_status(CIOT_ERR_TIMEOUT, 0, &status);

    snprintf(url, sizeof(url), "%s/partial-headers-drop", g_base_url);
    status = request_and_wait(url, 1000, 2000);
    assert_error_status(CIOT_ERR_CONNECTION, 0, &status);
    http_client_teardown();
}

// Contract row: connection reset before the status line, here while the request body is sent.
void test_ciot_http_client_reset_during_upload_is_connection(void)
{
    http_client_setup();
    static uint8_t body[CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE];
    memset(body, 'x', sizeof(body));
    char url[80];
    snprintf(url, sizeof(url), "%s/upload-reset", g_base_url);
    ciot_http_client_request_t request = {
        .url = url,
        .method = CIOT_HTTP_METHOD_POST,
        .transport = CIOT_HTTP_TRANSPORT_TCP,
        .timeout_ms = 1000,
        .body = body,
        .body_size = sizeof(body),
    };
    g_terminal_count = 0;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_request(g_client, &request));
    TEST_ASSERT_TRUE(wait_terminal(2000));
    TEST_ASSERT_EQUAL(1, g_terminal_count);
    ciot_http_client_status_t status;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_client_get_status(g_client, &status));
    assert_error_status(CIOT_ERR_CONNECTION, 0, &status);
    http_client_teardown();
}

static int g_core_tx_count;

static ciot_err_t core_capture_send_data(ciot_iface_t *iface, uint8_t *data, int size)
{
    (void)iface;
    (void)data;
    (void)size;
    g_core_tx_count++;
    return CIOT_ERR_OK;
}

void test_ciot_http_client_core_sync_commands_reply(void)
{
    http_client_setup();
    ciot_iface_t *target = (ciot_iface_t *)g_client;
    ciot_iface_t sender = {0};
    sender.info.id = 2;
    sender.info.type = CIOT_IFACE_TYPE_UART;
    sender.send_data = core_capture_send_data;
    g_core_tx_count = 0;

    ciot_msg_t msg = {0};
    msg.id = 7;
    msg.has_iface = true;
    msg.iface = target->info;
    msg.has_data = true;
    msg.data.which_type = CIOT_MSG_DATA_HTTP_CLIENT_TAG;
    msg.data.http_client.which_type = CIOT_HTTP_CLIENT_DATA_REQUEST_TAG;
    msg.data.http_client.request.which_type = CIOT_HTTP_CLIENT_REQ_SET_HEADER_TAG;
    strcpy(msg.data.http_client.request.set_header.header, "X-Test");
    strcpy(msg.data.http_client.request.set_header.value, "yes");
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_process_msg(target, &msg, &sender));
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_IDLE, target->req_status.state);
    TEST_ASSERT_EQUAL(1, g_core_tx_count);

    // Idle stop emits no STOPPED event, so Core must answer it right away.
    memset(&msg.data, 0, sizeof(msg.data));
    msg.data.which_type = CIOT_MSG_DATA_HTTP_CLIENT_TAG;
    msg.data.http_client.which_type = CIOT_HTTP_CLIENT_DATA_STOP_TAG;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_process_msg(target, &msg, &sender));
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_IDLE, target->req_status.state);
    TEST_ASSERT_EQUAL(2, g_core_tx_count);
    TEST_ASSERT_EQUAL(0, g_terminal_count);
    http_client_teardown();
}
