/**
 * @file ciot_sys_info_test.c
 * @brief SYS info identifies the running build.
 */

#include <stdlib.h>
#include "unity.h"
#include "ciot_sys.h"

void test_ciot_sys_info_identifies_build(void)
{
    ciot_sys_t sys = ciot_sys_new(NULL);
    ciot_sys_info_t info = CIOT_SYS_INFO_INIT_ZERO;

    TEST_ASSERT_EQUAL(CIOT_ERR_OK, ciot_sys_get_info(sys, &info));
    // The value in ciot_custom_config.h starts like a number with an exponent.
    TEST_ASSERT_EQUAL_STRING("1e5c0ffe-0a1b2c3d", info.build_id);
    TEST_ASSERT_EQUAL_STRING(CIOT_CONFIG_HARDWARE_NAME, info.hw_name);
    TEST_ASSERT_TRUE(info.has_features);
    // This host has no factory identifier.
    TEST_ASSERT_EQUAL(0, info.device_id.size);

    free(sys);
}
