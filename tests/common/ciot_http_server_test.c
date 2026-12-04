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
