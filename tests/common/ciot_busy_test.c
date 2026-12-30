#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "ciot.h"
#include "ciot_iface.h"

// Messages that the core does not need to process (data a device sends on its own, e.g. advs and
// acks from a BLE coprocessor over a UART) must reach the application even while the core is busy.

static ciot_t g_ciot;
static ciot_iface_t g_req_iface;
static ciot_iface_t g_dev_iface;
static ciot_iface_t g_ack_iface;
static ciot_iface_t *g_ifaces[4];
static ciot_msg_data_t g_cfg;
static ciot_msg_data_t *g_cfgs[4];

static int g_app_calls;
static int g_app_acks;
static ciot_iface_t *g_app_last_ack_sender;
static int g_app_dev_acks;
static ciot_event_type_t g_app_last_ack_type;
static ciot_msg_t g_app_last_msg;
static int g_busy_calls;
static ciot_err_t g_app_ret;
static uint8_t g_sent[512];
static int g_sent_size;
static ciot_iface_t *g_sent_iface;
static bool g_ack_sync;

static ciot_err_t mock_process_data(ciot_iface_t *iface, ciot_msg_data_t *data)
{
    (void)iface;
    (void)data;
    return CIOT_ERR_OK;
}

// An iface whose request is answered by an event, like a start: the request stays pending on it
// until it reports STARTED. With g_ack_sync it reports it right away, from inside process_data,
// while the core is still busy with the request; otherwise the test reports it later.
static ciot_err_t mock_ack_process_data(ciot_iface_t *iface, ciot_msg_data_t *data)
{
    (void)data;
    if(g_ack_sync)
    {
        return ciot_iface_send_event_type(iface, CIOT_EVENT_TYPE_STARTED);
    }
    return CIOT_ERR_OK;
}

static ciot_err_t mock_get_data(ciot_iface_t *iface, ciot_msg_data_t *data)
{
    (void)iface;
    (void)data;
    return CIOT_ERR_OK;
}

static ciot_err_t mock_send_data(ciot_iface_t *iface, uint8_t *data, int size)
{
    if(size > 0 && size <= (int)sizeof(g_sent))
    {
        memcpy(g_sent, data, size);
        g_sent_size = size;
        g_sent_iface = iface;
    }
    return CIOT_ERR_OK;
}

static ciot_err_t mock_app_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)args;
    if(event->type == CIOT_EVENT_TYPE_MSG && event->which_data == CIOT_EVENT_MSG_TAG)
    {
        g_app_calls++;
        g_app_last_msg = event->msg;
    }
    else if(ciot_iface_event_is_ack(event->type))
    {
        g_app_acks++;
        g_app_dev_acks += sender == &g_dev_iface;
        g_app_last_ack_sender = sender;
        g_app_last_ack_type = event->type;
    }
    return g_app_ret;
}

static ciot_err_t mock_busy_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)event;
    (void)args;
    g_busy_calls++;
    return CIOT_ERR_OK;
}

static void init_iface(ciot_iface_t *iface, ciot_iface_type_t type)
{
    memset(iface, 0, sizeof(*iface));
    iface->info.type = type;
    iface->process_data = mock_process_data;
    iface->get_data = mock_get_data;
    iface->send_data = mock_send_data;
}

static void busy_test_setup(void)
{
    g_ciot = ciot_new();
    TEST_ASSERT_NOT_NULL(g_ciot);

    // id 1: receives requests (e.g. MQTT); id 2: a device that sends data on its own (e.g. a UART);
    // id 3: an iface whose requests are answered by an event (e.g. a start acked by STARTED)
    init_iface(&g_req_iface, CIOT_IFACE_TYPE_MQTT_CLIENT);
    init_iface(&g_dev_iface, CIOT_IFACE_TYPE_UART);
    init_iface(&g_ack_iface, CIOT_IFACE_TYPE_UART);
    g_ack_iface.process_data = mock_ack_process_data;

    g_ifaces[0] = NULL;
    g_ifaces[1] = &g_req_iface;
    g_ifaces[2] = &g_dev_iface;
    g_ifaces[3] = &g_ack_iface;

    memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    g_cfgs[0] = NULL;
    g_cfgs[1] = &g_cfg;
    g_cfgs[2] = NULL;
    g_cfgs[3] = NULL;

    g_app_calls = 0;
    g_app_acks = 0;
    g_app_last_ack_sender = NULL;
    g_app_dev_acks = 0;
    g_app_last_ack_type = CIOT_EVENT_TYPE_UNKNOWN;
    g_busy_calls = 0;
    g_app_ret = CIOT_ERR_OK;
    g_sent_size = 0;
    g_sent_iface = NULL;
    g_ack_sync = false;
    memset(&g_app_last_msg, 0, sizeof(g_app_last_msg));

    ciot_cfg_t cfg = { 0 };
    cfg.ifaces.list = g_ifaces;
    cfg.ifaces.cfgs = g_cfgs;
    cfg.ifaces.count = 4;

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_start(g_ciot, &cfg));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    ciot_event_t started = { 0 };
    started.type = CIOT_EVENT_TYPE_STARTED;
    started.which_data = CIOT_EVENT_MSG_TAG;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_req_iface, &started));
    for (int i = 0; i < 4 && g_ciot->status.state != CIOT_STATE_STARTED; i++)
    {
        TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    }
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_set_event_handler(&g_ciot->iface, mock_app_handler, NULL));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_set_busy_handler(g_ciot, mock_busy_handler, NULL));
}

static void busy_test_cleanup(void)
{
    if(g_ciot != NULL)
    {
        free(g_ciot);
        g_ciot = NULL;
    }
}

static ciot_event_t raw_event(ciot_msg_t *msg)
{
    ciot_event_t event = { 0 };
    event.type = CIOT_EVENT_TYPE_MSG;
    event.which_data = CIOT_EVENT_RAW_TAG;
    event.raw.size = ciot_serializer_to_bytes(event.raw.bytes, sizeof(event.raw.bytes), msg, CIOT_MSG_FIELDS);
    TEST_ASSERT_GREATER_THAN(0, event.raw.size);
    return event;
}

// A request for a core iface: takes the receiver and makes the core busy until the next ciot_task
static void make_core_busy(void)
{
    ciot_msg_t req = { 0 };
    req.id = 100;
    req.type = CIOT_MSG_TYPE_REQUEST;
    req.has_iface = true;
    req.iface.type = CIOT_IFACE_TYPE_MQTT_CLIENT;
    req.iface.id = 1;
    req.has_data = true;
    req.data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    req.data.get_data.type = CIOT_DATA_TYPE_STATUS;

    ciot_event_t event = raw_event(&req);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_req_iface, &event));
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL(0, g_app_calls);
}

// A message the device sends on its own, like an ack: a response without iface
static ciot_msg_t device_data_msg(uint32_t id)
{
    ciot_msg_t msg = { 0 };
    msg.id = id;
    msg.type = CIOT_MSG_TYPE_RESPONSE;
    msg.has_data = true;
    msg.data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    msg.data.get_data.type = CIOT_DATA_TYPE_INFO;
    return msg;
}

#if CIOT_CONFIG_DIRECT_MSG == 1

void test_ciot_busy_device_data_does_not_take_receiver(void)
{
    busy_test_setup();

    ciot_msg_t msg = device_data_msg(7);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    // Before: the core went busy and the message reached the application only on the next ciot_task
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_EQUAL(1, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(7, g_app_last_msg.id);

    busy_test_cleanup();
}

// Device data is decoded apart from receiver.event, so another sender's request is never overwritten
void test_ciot_busy_device_data_leaves_receiver_untouched(void)
{
    busy_test_setup();

    g_ciot->receiver.event.msg.id = 55;
    ciot_msg_t msg = device_data_msg(11);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(1, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(11, g_app_last_msg.id);
    TEST_ASSERT_EQUAL_UINT32(55, g_ciot->receiver.event.msg.id);

    busy_test_cleanup();
}

void test_ciot_busy_device_data_reaches_app_while_busy(void)
{
    busy_test_setup();
    make_core_busy();

    ciot_msg_t msg = device_data_msg(8);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(0, g_busy_calls);
    TEST_ASSERT_EQUAL(1, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(8, g_app_last_msg.id);

    // The pending request is untouched and still processed on the next task
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL_UINT32(100, g_ciot->receiver.event.msg.id);
    TEST_ASSERT_TRUE(g_ciot->receiver.sender == &g_req_iface);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);

    busy_test_cleanup();
}

void test_ciot_busy_custom_msg_reaches_app_while_busy(void)
{
    busy_test_setup();
    make_core_busy();

    ciot_msg_t msg = { 0 };
    msg.id = 9;
    msg.has_iface = true;
    msg.iface.type = CIOT_IFACE_TYPE_CUSTOM;
    msg.iface.id = 5;
    msg.has_data = true;
    msg.data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(0, g_busy_calls);
    TEST_ASSERT_EQUAL(1, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(9, g_app_last_msg.id);
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL_UINT32(100, g_ciot->receiver.event.msg.id);

    busy_test_cleanup();
}

// Device data that finds the direct buffer in use takes the receiver: it is not dispatched from
// receiver.event, which the next sender could overwrite while the application reads it
void test_ciot_busy_device_data_takes_receiver_when_direct_in_use(void)
{
    busy_test_setup();
    g_ciot->direct.in_use = true;

    ciot_msg_t msg = device_data_msg(13);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL(0, g_app_calls);
    g_ciot->direct.in_use = false;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_EQUAL(1, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(13, g_app_last_msg.id);

    busy_test_cleanup();
}

#else // CIOT_CONFIG_DIRECT_MSG == 0 (default): device data takes the receiver, as before

void test_ciot_busy_device_data_takes_receiver_by_default(void)
{
    busy_test_setup();

    ciot_msg_t msg = device_data_msg(7);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    // Reaches the application only from ciot_task
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL(0, g_app_calls);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_EQUAL(1, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(7, g_app_last_msg.id);

    busy_test_cleanup();
}

void test_ciot_busy_device_data_dropped_while_busy_by_default(void)
{
    busy_test_setup();
    make_core_busy();

    ciot_msg_t msg = device_data_msg(8);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_BUSY, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(1, g_busy_calls);
    TEST_ASSERT_EQUAL(0, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(100, g_ciot->receiver.event.msg.id);

    busy_test_cleanup();
}

#endif // CIOT_CONFIG_DIRECT_MSG

// A frame that does not decode is dropped: it neither reaches the application nor takes the receiver
void test_ciot_busy_corrupt_msg_dropped(void)
{
    busy_test_setup();

    ciot_event_t event = { 0 };
    event.type = CIOT_EVENT_TYPE_MSG;
    event.which_data = CIOT_EVENT_RAW_TAG;
    event.raw.bytes[0] = 0xFF;
    event.raw.bytes[1] = 0xFF;
    event.raw.bytes[2] = 0xFF;
    event.raw.size = 3;
    TEST_ASSERT_EQUAL(CIOT_ERR_DESERIALIZATION, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(0, g_app_calls);
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);

    busy_test_cleanup();
}

// The error sent back for a failed CUSTOM msg carries the iface id it was addressed to
void test_ciot_busy_custom_error_carries_iface_id(void)
{
    busy_test_setup();
    g_app_ret = CIOT_ERR_FAIL;

    ciot_msg_t msg = { 0 };
    msg.id = 12;
    msg.has_iface = true;
    msg.iface.type = CIOT_IFACE_TYPE_CUSTOM;
    msg.iface.id = 5;
    msg.has_data = true;
    msg.data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_GREATER_THAN(0, g_sent_size);
    ciot_msg_t sent = { 0 };
    TEST_ASSERT_GREATER_THAN(0, ciot_serializer_from_bytes(g_sent, g_sent_size, &sent, CIOT_MSG_FIELDS));
    TEST_ASSERT_EQUAL(CIOT_IFACE_TYPE_CUSTOM, sent.iface.type);
    TEST_ASSERT_EQUAL_UINT32(5, sent.iface.id);
    TEST_ASSERT_EQUAL(CIOT_ERR_FAIL, sent.error);

    busy_test_cleanup();
}

// The error reply to a failed CUSTOM msg does not clear a request pending on the sender, so its
// answer can still be forwarded
void test_ciot_busy_custom_error_keeps_pending_request(void)
{
    busy_test_setup();
    g_app_ret = CIOT_ERR_FAIL;
    g_dev_iface.req_status.state = CIOT_IFACE_REQ_STATE_SENDED;

    ciot_msg_t msg = { 0 };
    msg.id = 14;
    msg.has_iface = true;
    msg.iface.type = CIOT_IFACE_TYPE_CUSTOM;
    msg.iface.id = 5;
    msg.has_data = true;
    msg.data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_GREATER_THAN(0, g_sent_size);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_SENDED, g_dev_iface.req_status.state);

    busy_test_cleanup();
}

void test_ciot_busy_request_still_rejected_while_busy(void)
{
    busy_test_setup();
    make_core_busy();

    ciot_msg_t req = { 0 };
    req.id = 101;
    req.type = CIOT_MSG_TYPE_REQUEST;
    req.has_iface = true;
    req.iface.type = CIOT_IFACE_TYPE_UART;
    req.iface.id = 2;
    req.has_data = true;
    req.data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    ciot_event_t event = raw_event(&req);
    TEST_ASSERT_EQUAL(CIOT_ERR_BUSY, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(1, g_busy_calls);
    TEST_ASSERT_EQUAL(0, g_app_calls);
    TEST_ASSERT_EQUAL_UINT32(100, g_ciot->receiver.event.msg.id);

    busy_test_cleanup();
}

// An answer to a request pending on the sender still goes through the receiver (ciot_busy_task forwards it)
void test_ciot_busy_answer_to_pending_request_takes_receiver(void)
{
    busy_test_setup();

    g_dev_iface.req_status.state = CIOT_IFACE_REQ_STATE_SENDED;

    ciot_msg_t msg = device_data_msg(10);
    ciot_event_t event = raw_event(&msg);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_dev_iface, &event));

    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL(0, g_app_calls);

    busy_test_cleanup();
}

// Requests answered by an event of the target iface (e.g. a start acked by STARTED). The request
// stays pending on the iface (req_status), not on the core, and the ack is forwarded to the
// requester as the response.

static void send_ack_iface_request(uint32_t id)
{
    ciot_msg_t req = { 0 };
    req.id = id;
    req.type = CIOT_MSG_TYPE_REQUEST;
    req.has_iface = true;
    req.iface = g_ack_iface.info;
    req.has_data = true;
    req.data.which_type = CIOT_MSG_DATA_UART_TAG;

    ciot_event_t event = raw_event(&req);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_req_iface, &event));
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
}

// The requester got the ack of the target iface as the response to its request
static void assert_ack_response_sent(uint32_t id)
{
    TEST_ASSERT_TRUE(g_sent_iface == &g_req_iface);
    ciot_msg_t sent = { 0 };
    TEST_ASSERT_GREATER_THAN(0, ciot_serializer_from_bytes(g_sent, g_sent_size, &sent, CIOT_MSG_FIELDS));
    TEST_ASSERT_EQUAL_UINT32(id, sent.id);
    TEST_ASSERT_EQUAL(CIOT_MSG_TYPE_RESPONSE, sent.type);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, sent.error);
    TEST_ASSERT_EQUAL(g_ack_iface.info.type, sent.iface.type);
    TEST_ASSERT_EQUAL_UINT32(g_ack_iface.info.id, sent.iface.id);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_IDLE, g_ack_iface.req_status.state);
}

// The ack comes from inside the request, while the core is busy with it: it is kept
// (PENDING_EVENT) and answers the request on the next ciot_task, instead of being dropped as busy.
void test_ciot_pending_event_sync_ack_answers_request(void)
{
    busy_test_setup();
    g_ack_sync = true;

    send_ack_iface_request(200);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    TEST_ASSERT_EQUAL(CIOT_STATE_PENDING_EVENT, g_ciot->status.state);
    TEST_ASSERT_EQUAL(0, g_busy_calls);
    TEST_ASSERT_NULL(g_sent_iface);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    assert_ack_response_sent(200);

    busy_test_cleanup();
}

void test_ciot_pending_event_sync_ack_answers_same_iface_request(void)
{
    busy_test_setup();
    g_ack_sync = true;

    ciot_msg_t req = {0};
    req.id = 203;
    req.type = CIOT_MSG_TYPE_REQUEST;
    req.has_iface = true;
    req.iface = g_ack_iface.info;
    req.has_data = true;
    req.data.which_type = CIOT_MSG_DATA_UART_TAG;

    ciot_event_t event = raw_event(&req);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&g_ack_iface, &event));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_PENDING_EVENT, g_ciot->status.state);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_TRUE(g_sent_iface == &g_ack_iface);
    ciot_msg_t sent = {0};
    TEST_ASSERT_GREATER_THAN(0, ciot_serializer_from_bytes(g_sent, g_sent_size, &sent, CIOT_MSG_FIELDS));
    TEST_ASSERT_EQUAL_UINT32(req.id, sent.id);
    TEST_ASSERT_EQUAL(CIOT_MSG_TYPE_RESPONSE, sent.type);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_IDLE, g_ack_iface.req_status.state);

    busy_test_cleanup();
}

// An event from another iface while the ack is pending is dropped (busy handler) and does not
// overwrite the ack, so the response still reaches the requester.
void test_ciot_pending_event_other_iface_does_not_overwrite_ack(void)
{
    busy_test_setup();
    g_ack_sync = true;

    send_ack_iface_request(201);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_PENDING_EVENT, g_ciot->status.state);

#if CIOT_CONFIG_EVENT_SLOT == 1
    // No request is pending on g_dev_iface: its ack waits in the event slot instead of being dropped
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_dev_iface, CIOT_EVENT_TYPE_STARTED));
    TEST_ASSERT_EQUAL(0, g_busy_calls);
#else
    TEST_ASSERT_EQUAL(CIOT_ERR_BUSY, ciot_iface_send_event_type(&g_dev_iface, CIOT_EVENT_TYPE_STARTED));
    TEST_ASSERT_EQUAL(1, g_busy_calls);
#endif
    // The pending event is still the ack (the next ciot_task takes the sender from its iface)
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_STARTED, g_ciot->receiver.event.type);
    TEST_ASSERT_EQUAL_UINT32(g_ack_iface.info.id, g_ciot->receiver.event.msg.iface.id);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    assert_ack_response_sent(201);
#if CIOT_CONFIG_EVENT_SLOT == 1
    TEST_ASSERT_EQUAL(1, g_app_dev_acks);
#endif

    busy_test_cleanup();
}

// Without an application handler, an event that is only for the application does not replace the ack
// that waits for the next ciot_task (e.g. MQTT SUBSCRIBED right after STARTED), so the requester gets
// its answer.
static void check_app_event_keeps_ack(ciot_event_type_t type, uint32_t id)
{
    busy_test_setup();
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_set_event_handler(&g_ciot->iface, NULL, NULL));

    send_ack_iface_request(id);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_ack_iface, CIOT_EVENT_TYPE_STARTED));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_ack_iface, type));

    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_STARTED, g_ciot->receiver.event.type);
    TEST_ASSERT_EQUAL(0, g_busy_calls);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    assert_ack_response_sent(id);

    busy_test_cleanup();
}

void test_ciot_app_events_without_handler_keep_pending_ack(void)
{
    check_app_event_keeps_ack(CIOT_EVENT_TYPE_INTERNAL, 204);
    check_app_event_keeps_ack(CIOT_EVENT_TYPE_DATA, 205);
    check_app_event_keeps_ack(CIOT_EVENT_TYPE_CUSTOM, 206);
}

// The ack comes later: the core does not wait for it. It is back to STARTED and takes other
// requests while the request is pending on the iface, and the late ack still answers it.
void test_ciot_pending_event_async_ack_does_not_block_core(void)
{
    busy_test_setup();

    send_ack_iface_request(202);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_RECEIVED, g_ack_iface.req_status.state);
    TEST_ASSERT_NULL(g_sent_iface);

    // Another request is taken and answered meanwhile
    g_app_calls = 0;
    make_core_busy();
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_TRUE(g_sent_iface == &g_req_iface);
    TEST_ASSERT_EQUAL(CIOT_IFACE_REQ_STATE_RECEIVED, g_ack_iface.req_status.state);

    // The late ack answers the first request
    g_sent_iface = NULL;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_ack_iface, CIOT_EVENT_TYPE_STARTED));
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));

    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    assert_ack_response_sent(202);
    TEST_ASSERT_EQUAL(0, g_busy_calls);

    busy_test_cleanup();
}

#if CIOT_CONFIG_EVENT_SLOT == 1

// An ack of an iface with no request pending on it (e.g. the end of an HTTP request the application
// made directly) does not make the core busy: it reaches the application from the next ciot_task.
void test_ciot_event_slot_ack_does_not_make_core_busy(void)
{
    busy_test_setup();

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_dev_iface, CIOT_EVENT_TYPE_DONE));
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_EQUAL(0, g_app_acks);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(1, g_app_acks);
    TEST_ASSERT_TRUE(g_app_last_ack_sender == &g_dev_iface);
    TEST_ASSERT_EQUAL(CIOT_EVENT_TYPE_DONE, g_app_last_ack_type);
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);

    // Delivered once
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(1, g_app_acks);

    busy_test_cleanup();
}

// The case seen on the PD gateway: an HTTP server request arriving right after the ack is taken,
// instead of being dropped as busy.
void test_ciot_event_slot_request_after_ack_is_taken(void)
{
    busy_test_setup();

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_dev_iface, CIOT_EVENT_TYPE_DONE));
    make_core_busy();
    TEST_ASSERT_EQUAL(0, g_busy_calls);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(1, g_app_dev_acks);
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_TRUE(g_sent_iface == &g_req_iface);

    busy_test_cleanup();
}

// An ack arriving while the core is busy with a request is kept, not dropped, and the request is
// still answered.
void test_ciot_event_slot_ack_kept_while_busy(void)
{
    busy_test_setup();
    make_core_busy();

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_dev_iface, CIOT_EVENT_TYPE_ERROR));
    TEST_ASSERT_EQUAL(0, g_busy_calls);
    TEST_ASSERT_EQUAL_UINT32(100, g_ciot->receiver.event.msg.id);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(1, g_app_dev_acks);
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);
    TEST_ASSERT_TRUE(g_sent_iface == &g_req_iface);

    busy_test_cleanup();
}

// One event at a time: while the slot holds an ack, the next one takes the receiver, as before.
void test_ciot_event_slot_in_use_takes_receiver(void)
{
    busy_test_setup();

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_dev_iface, CIOT_EVENT_TYPE_DONE));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event_type(&g_req_iface, CIOT_EVENT_TYPE_STOPPED));
    TEST_ASSERT_EQUAL(CIOT_STATE_BUSY, g_ciot->status.state);

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_task(g_ciot));
    TEST_ASSERT_EQUAL(2, g_app_acks);
    TEST_ASSERT_EQUAL(CIOT_STATE_STARTED, g_ciot->status.state);

    busy_test_cleanup();
}

#endif // CIOT_CONFIG_EVENT_SLOT
