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
    memset(ifaces, 0, sizeof(ifaces));
    memset(list, 0, sizeof(list));

    for (size_t i = 0; i < TEST_IFACE_COUNT; i++)
    {
        ifaces[i].info.type = (ciot_iface_type_t)(CIOT_IFACE_TYPE_CUSTOM + (i % 2));
        list[i] = &ifaces[i];
    }

    core->ifaces.list = list;
    core->ifaces.count = TEST_IFACE_COUNT;

    ciot_info_t info = {0};
    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_get_ifaces_info(core, &info));
    TEST_ASSERT_EQUAL_UINT32(sizeof(info.ifaces) / sizeof(info.ifaces[0]), info.ifaces_count);
    TEST_ASSERT_EQUAL(list[0]->info.type, info.ifaces[0]);
    TEST_ASSERT_EQUAL(list[info.ifaces_count - 1]->info.type, info.ifaces[info.ifaces_count - 1]);

    free(core);
}
