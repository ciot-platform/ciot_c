#include <string.h>

#include "unity.h"
#include <stdlib.h>
#include "ciot.h"

// Ifaces that deliver events from their own task or interrupt (a UART RX task, an HTTP
// server task...) each get an event buffer. Before, every iface wrote the same buffer, and
// an event from one iface could overwrite the bytes another iface's handler was still reading.

static ciot_iface_t *other_sender;
static uint8_t other_bytes[] = {0x12, 0x04, 0x08, 0x63};
static ciot_event_t *seen_event;
static uint8_t seen_bytes[8];
static int seen_size;

static ciot_err_t other_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)event;
    (void)args;
    return CIOT_ERR_OK;
}

// Handler of the first iface: another iface delivers its event while this one is being handled
// (what another task does when it preempts this one), then this one reads its own bytes.
static ciot_err_t reading_handler(ciot_iface_t *sender, ciot_event_t *event, void *args)
{
    (void)sender;
    (void)args;
    seen_event = event;
    if (other_sender != NULL)
    {
        ciot_iface_send_event_data(other_sender, CIOT_EVENT_TYPE_MSG, other_bytes, sizeof(other_bytes));
    }
    seen_size = event->raw.size;
    memcpy(seen_bytes, event->raw.bytes, seen_size < (int)sizeof(seen_bytes) ? seen_size : (int)sizeof(seen_bytes));
    return CIOT_ERR_OK;
}

static void reset_seen(void)
{
    other_sender = NULL;
    seen_event = NULL;
    seen_size = 0;
    memset(seen_bytes, 0, sizeof(seen_bytes));
}

void test_ciot_iface_event_buf_keeps_event_while_other_iface_delivers(void)
{
    ciot_iface_t rx = {0};
    ciot_iface_t other = {0};
    uint8_t frame[] = {0x60, 0x01, 0x01};

    reset_seen();
    ciot_iface_set_event_handler(&rx, reading_handler, NULL);
    ciot_iface_set_event_handler(&other, other_handler, NULL);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_alloc_event_buf(&rx));
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_alloc_event_buf(&other));
    other_sender = &other;

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_process_data(&rx, frame, sizeof(frame), CIOT_EVENT_TYPE_MSG));

    TEST_ASSERT_EQUAL_PTR(rx.event_buf, seen_event);
    TEST_ASSERT_EQUAL(sizeof(frame), seen_size);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(frame, seen_bytes, sizeof(frame));

    free(rx.event_buf);
    free(other.event_buf);
}

void test_ciot_iface_event_buf_shared_without_own_buffer(void)
{
    ciot_iface_t a = {0};
    ciot_iface_t b = {0};
    uint8_t data[] = {0x01};
    ciot_event_t *seen_a;

    reset_seen();
    ciot_iface_set_event_handler(&a, reading_handler, NULL);
    ciot_iface_set_event_handler(&b, reading_handler, NULL);

    ciot_iface_send_event_data(&a, CIOT_EVENT_TYPE_MSG, data, sizeof(data));
    seen_a = seen_event;
    ciot_iface_send_event_data(&b, CIOT_EVENT_TYPE_MSG, data, sizeof(data));

    TEST_ASSERT_NOT_NULL(seen_a);
    TEST_ASSERT_EQUAL_PTR(seen_a, seen_event);
}

void test_ciot_iface_event_buf_alloc_once(void)
{
    ciot_iface_t iface = {0};

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_alloc_event_buf(&iface));
    ciot_event_t *first = iface.event_buf;
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_alloc_event_buf(&iface));
    TEST_ASSERT_EQUAL_PTR(first, iface.event_buf);
    TEST_ASSERT_EQUAL(CIOT_ERR_NULL_ARG, ciot_iface_alloc_event_buf(NULL));

    free(iface.event_buf);
}
