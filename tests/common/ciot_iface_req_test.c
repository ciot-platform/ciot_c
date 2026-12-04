#include <string.h>

#include "unity.h"
#include "ciot.h"

static int sender_tx_count;

static ciot_err_t failing_process_data(ciot_iface_t *iface, ciot_msg_data_t *data)
{
    (void)iface;
    (void)data;
    return CIOT_ERR_FAIL;
}

static ciot_err_t capture_send_data(ciot_iface_t *iface, uint8_t *data, int size)
{
    (void)iface;
    (void)data;
    (void)size;
    sender_tx_count++;
    return CIOT_ERR_OK;
}

void test_ciot_iface_failed_request_releases_target_iface(void)
{
    ciot_iface_t target = {0};
    ciot_iface_t sender = {0};
    ciot_msg_t msg = {0};

    target.info.id = 5;
    target.info.type = CIOT_IFACE_TYPE_HTTP_SERVER;
    target.process_data = failing_process_data;
    sender.info.id = 2;
    sender.info.type = CIOT_IFACE_TYPE_UART;
    sender.send_data = capture_send_data;
    sender_tx_count = 0;

    msg.id = 42;
    msg.has_iface = true;
    msg.iface = target.info;
    msg.has_data = true;
    msg.data.which_type = CIOT_MSG_DATA_HTTP_SERVER_TAG;
    msg.data.http_server.which_type = CIOT_HTTP_SERVER_DATA_CONFIG_TAG;

    ciot_iface_process_msg(&target, &msg, &sender);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_IDLE, target.req_status.state);
    TEST_ASSERT_EQUAL(1, sender_tx_count);
}
