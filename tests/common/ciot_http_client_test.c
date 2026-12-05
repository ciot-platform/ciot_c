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

static void server_handler(struct mg_connection *connection, int event, void *event_data)
{
    if (event != MG_EV_HTTP_MSG)
    {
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
    if (mg_match(message->uri, mg_str("/error"), NULL))
    {
        mg_http_reply(connection, 404, "Content-Type: text/plain\r\n", "missing");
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

    uint8_t oversized[CIOT_CONFIG_HTTP_CLIENT_REQUEST_BODY_SIZE + 1] = {0};
    request.url = "http://127.0.0.1:18888/ok";
    request.body = oversized;
    request.body_size = sizeof(oversized);
    TEST_ASSERT_EQUAL(CIOT_ERR_OVERFLOW, ciot_http_client_request(g_client, &request));
    http_client_teardown();
}
