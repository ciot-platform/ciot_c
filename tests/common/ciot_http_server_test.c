#include <string.h>

#include "unity.h"
#include "ciot.h"
#include "ciot_http_server.h"
#include "mongoose.h"

static void poll_until_started(struct mg_mgr *mgr, ciot_http_server_t server)
{
    ciot_http_server_status_t status = {0};
    for (int i = 0; i < 20; i++)
    {
        mg_mgr_poll(mgr, 10);
        status = ((ciot_http_server_base_t *)server)->status;
        if (status.state == CIOT_HTTP_SERVER_STATE_STARTED)
        {
            return;
        }
    }
    TEST_ASSERT_EQUAL_INT(CIOT_HTTP_SERVER_STATE_STARTED, status.state);
}

static bool g_rsp_done;
static int g_rsp_status;
static bool g_rsp_retry_after;

static ciot_err_t busy_core_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)event;
    (void)args;
    return CIOT_ERR_BUSY;
}

static void post_client_fn(struct mg_connection *c, int ev, void *ev_data)
{
    if (ev == MG_EV_CONNECT)
    {
        mg_printf(c, "POST /ciot HTTP/1.0\r\nContent-Length: 2\r\n\r\n\x08\x01");
    }
    else if (ev == MG_EV_HTTP_MSG)
    {
        struct mg_http_message *hm = (struct mg_http_message *)ev_data;
        g_rsp_status = mg_http_status(hm);
        g_rsp_retry_after = mg_http_get_header(hm, "Retry-After") != NULL;
        g_rsp_done = true;
        c->is_closing = 1;
    }
    else if (ev == MG_EV_ERROR)
    {
        g_rsp_done = true;
    }
}

static int g_stopped_events;

static ciot_err_t count_stopped_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)args;
    g_stopped_events += event->type == CIOT_EVENT_TYPE_STOPPED;
    return CIOT_ERR_OK;
}

// The states a client sees; the ESP-IDF servers report the same ones for the same steps.
void test_ciot_http_server_status_follows_start_and_stop(void)
{
    struct mg_mgr mgr;
    mg_mgr_init(&mgr);
    ciot_http_server_t server = ciot_http_server_new(&mgr);
    ciot_http_server_t other = ciot_http_server_new(&mgr);
    TEST_ASSERT_NOT_NULL(server);
    TEST_ASSERT_NOT_NULL(other);
    ciot_http_server_base_t *base = (ciot_http_server_base_t *)server;
    ciot_http_server_base_t *other_base = (ciot_http_server_base_t *)other;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_set_event_handler(&base->iface, count_stopped_handler, NULL));
    g_stopped_events = 0;

    ciot_http_server_cfg_t cfg = {0};
    strncpy(cfg.address, "http://127.0.0.1", sizeof(cfg.address) - 1);
    strncpy(cfg.route, "/ciot", sizeof(cfg.route) - 1);
    cfg.port = 46117;
    TEST_ASSERT_EQUAL_INT(CIOT_HTTP_SERVER_STATE_STOPPED, base->status.state);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(server, &cfg));
    poll_until_started(&mgr, server);

    // The port is in use
    TEST_ASSERT_NOT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(other, &cfg));
    TEST_ASSERT_EQUAL_INT(CIOT_HTTP_SERVER_STATE_ERROR, other_base->status.state);
    TEST_ASSERT_EQUAL_INT(CIOT_HTTP_SERVER_STATE_STARTED, base->status.state);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_stop(server));
    TEST_ASSERT_EQUAL_INT(CIOT_HTTP_SERVER_STATE_STOPPED, base->status.state);
    TEST_ASSERT_EQUAL_INT(1, g_stopped_events);

    // No event answers the stop of a stopped server, so the request does not stay pending
    base->iface.req_status.state = CIOT_IFACE_REQ_STATE_RECEIVED;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_stop(server));
    TEST_ASSERT_EQUAL_INT(1, g_stopped_events);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_IDLE, base->iface.req_status.state);

    mg_mgr_poll(&mgr, 10);
    free(server);
    free(other);
    mg_mgr_free(&mgr);
}

// A message the core does not take (busy) gets a 503 right away: before, no response was sent and
// the client waited for its own timeout.
void test_ciot_http_server_busy_core_answers_503(void)
{
    struct mg_mgr mgr;
    mg_mgr_init(&mgr);
    ciot_http_server_t server = ciot_http_server_new(&mgr);
    TEST_ASSERT_NOT_NULL(server);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_set_event_handler((ciot_iface_t *)server, busy_core_handler, NULL));

    ciot_http_server_cfg_t cfg = {0};
    strncpy(cfg.address, "http://127.0.0.1", sizeof(cfg.address) - 1);
    strncpy(cfg.route, "/ciot", sizeof(cfg.route) - 1);
    cfg.port = 46114;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(server, &cfg));
    poll_until_started(&mgr, server);

    g_rsp_done = false;
    g_rsp_status = 0;
    g_rsp_retry_after = false;
    TEST_ASSERT_NOT_NULL(mg_http_connect(&mgr, "http://127.0.0.1:46114", post_client_fn, NULL));
    for (int i = 0; i < 100 && !g_rsp_done; i++)
    {
        mg_mgr_poll(&mgr, 10);
    }

    TEST_ASSERT_TRUE(g_rsp_done);
    TEST_ASSERT_EQUAL_INT(503, g_rsp_status);
    TEST_ASSERT_TRUE(g_rsp_retry_after);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_stop(server));
    mg_mgr_poll(&mgr, 10);
    free(server);
    mg_mgr_free(&mgr);
}

static int g_rsp_count;

static void pipelined_client_fn(struct mg_connection *c, int ev, void *ev_data)
{
    if (ev == MG_EV_CONNECT)
    {
        mg_printf(c, "POST /ciot HTTP/1.1\r\nContent-Length: 2\r\n\r\n\x08\x01"
                     "POST /ciot HTTP/1.1\r\nContent-Length: 2\r\n\r\n\x08\x01");
    }
    else if (ev == MG_EV_HTTP_MSG)
    {
        struct mg_http_message *hm = (struct mg_http_message *)ev_data;
        if (mg_http_status(hm) == 503)
        {
            g_rsp_count++;
        }
        if (g_rsp_count == 2)
        {
            g_rsp_done = true;
            c->is_closing = 1;
        }
    }
    else if (ev == MG_EV_ERROR || ev == MG_EV_CLOSE)
    {
        g_rsp_done = true;
    }
}

// After a rejection the connection takes the next request: Mongoose holds further requests while
// the response is in progress (is_resp), so the 503 must end it.
void test_ciot_http_server_rejected_keeps_connection_usable(void)
{
    struct mg_mgr mgr;
    mg_mgr_init(&mgr);
    ciot_http_server_t server = ciot_http_server_new(&mgr);
    TEST_ASSERT_NOT_NULL(server);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_set_event_handler((ciot_iface_t *)server, busy_core_handler, NULL));

    ciot_http_server_cfg_t cfg = {0};
    strncpy(cfg.address, "http://127.0.0.1", sizeof(cfg.address) - 1);
    strncpy(cfg.route, "/ciot", sizeof(cfg.route) - 1);
    cfg.port = 46115;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(server, &cfg));
    poll_until_started(&mgr, server);

    g_rsp_done = false;
    g_rsp_count = 0;
    TEST_ASSERT_NOT_NULL(mg_http_connect(&mgr, "http://127.0.0.1:46115", pipelined_client_fn, NULL));
    for (int i = 0; i < 100 && !g_rsp_done; i++)
    {
        mg_mgr_poll(&mgr, 10);
    }

    TEST_ASSERT_EQUAL_INT(2, g_rsp_count);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_stop(server));
    mg_mgr_poll(&mgr, 10);
    free(server);
    mg_mgr_free(&mgr);
}

void test_ciot_http_server_rebind_releases_previous_listener(void)
{
    struct mg_mgr mgr;
    mg_mgr_init(&mgr);
    ciot_http_server_t server = ciot_http_server_new(&mgr);
    TEST_ASSERT_NOT_NULL(server);

    ciot_http_server_cfg_t cfg = {0};
    strncpy(cfg.address, "http://127.0.0.1", sizeof(cfg.address) - 1);
    strncpy(cfg.route, "/ciot", sizeof(cfg.route) - 1);

    cfg.port = 46112;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(server, &cfg));
    poll_until_started(&mgr, server);

    cfg.port = 46113;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(server, &cfg));
    poll_until_started(&mgr, server);

    cfg.port = 46112;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_start(server, &cfg));
    poll_until_started(&mgr, server);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_stop(server));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_http_server_stop(server));
    mg_mgr_poll(&mgr, 10);

    free(server);
    mg_mgr_free(&mgr);
}
