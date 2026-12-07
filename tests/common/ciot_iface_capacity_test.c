#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "ciot.h"

void test_ciot_iface_metadata_is_bounded_by_generated_capacity(void)
{
    ciot_t core = ciot_new();
    TEST_ASSERT_NOT_NULL(core);

    enum { TEST_IFACE_COUNT = 20 };
    ciot_iface_t ifaces[TEST_IFACE_COUNT];
    ciot_iface_t *list[TEST_IFACE_COUNT];
    ciot_msg_data_t *cfgs[TEST_IFACE_COUNT];
    memset(ifaces, 0, sizeof(ifaces));
    memset(list, 0, sizeof(list));
    memset(cfgs, 0, sizeof(cfgs));

    for (size_t i = 0; i < TEST_IFACE_COUNT; i++)
    {
        ifaces[i].info.type = (ciot_iface_type_t)(CIOT_IFACE_TYPE_CUSTOM + (i % 2));
        list[i] = &ifaces[i];
    }

    ciot_cfg_t cfg = {0};
    cfg.ifaces.list = list;
    cfg.ifaces.cfgs = cfgs;
    cfg.ifaces.count = TEST_IFACE_COUNT;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_start(core, &cfg));

    ciot_info_t info = {0};
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_get_ifaces_info(core, &info));
    TEST_ASSERT_EQUAL_UINT32(sizeof(info.ifaces) / sizeof(info.ifaces[0]), info.ifaces_count);
    TEST_ASSERT_EQUAL(list[0]->info.type, info.ifaces[0]);
    TEST_ASSERT_EQUAL(list[info.ifaces_count - 1]->info.type, info.ifaces[info.ifaces_count - 1]);

    const size_t capacity = sizeof(info.ifaces) / sizeof(info.ifaces[0]);
    ciot_info_t info_guard = core->info;
    ciot_event_t started = {0};
    started.type = CIOT_EVENT_TYPE_STARTED;
    started.which_data = CIOT_EVENT_MSG_TAG;
    started.msg.has_iface = true;
    started.msg.iface = ifaces[capacity].info;
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_iface_send_event(&ifaces[capacity], &started));
    TEST_ASSERT_EQUAL_MEMORY(&info_guard, &core->info, sizeof(info_guard));
    TEST_ASSERT_EQUAL(CIOT_IFACE_STATE_STARTED, ifaces[capacity].state);
    TEST_ASSERT_EQUAL(CIOT_IFACE_STATE_STARTED, ciot_iface_get_state(core, capacity));

    free(core);
}
