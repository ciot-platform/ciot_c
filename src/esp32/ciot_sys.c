/**
 * @file ciot_sys.c
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-12-11
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#include "ciot_config.h"

#if CIOT_CONFIG_FEATURE_SYS == 1 && defined(CIOT_PLATFORM_ESP32)

#include "ciot_sys.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "ciot_sys.h"
#include "ciot_timer.h"
#include "ciot_err.h"
#include "ciot_ntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

// static const char *TAG = "ciot_sys";

struct ciot_sys
{
    ciot_sys_base_t base;
    EventGroupHandle_t event_group;
};

#define CIOT_SYS_RESET_COUNT_MAGIC 0x52435354UL

// RTC RAM is not initialized on any boot: the magic tells a counter written by this code from
// whatever the RAM held (e.g. a first boot after power-on reported as brownout).
RTC_NOINIT_ATTR static uint32_t rst_count_magic;
RTC_NOINIT_ATTR static uint32_t rst_count;

ciot_sys_t ciot_sys_new(void *handle)
{
    ciot_sys_t self = calloc(1, sizeof(struct ciot_sys));
    self->event_group = xEventGroupCreate();
    ciot_sys_init(self);
    if (esp_efuse_mac_get_default(self->base.info.device_id.bytes) == ESP_OK)
    {
        self->base.info.device_id.size = 6;
    }
    return self;
}

ciot_err_t ciot_sys_start(ciot_sys_t self, ciot_sys_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);

    ciot_sys_base_t *base = &self->base;

    esp_reset_reason_t reason = esp_reset_reason();
    if (rst_count_magic != CIOT_SYS_RESET_COUNT_MAGIC || reason == ESP_RST_POWERON || reason == ESP_RST_SW)
    {
        rst_count_magic = CIOT_SYS_RESET_COUNT_MAGIC;
        rst_count = 0;
    }

    rst_count++;
    base->status.reset_reason = reason;
    base->status.reset_count = rst_count;

    ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STARTED);

    return CIOT_ERR_OK;
}

ciot_err_t ciot_sys_stop(ciot_sys_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    return CIOT_ERR_NOT_SUPPORTED;
}

ciot_err_t ciot_sys_task(ciot_sys_t self)
{
    ciot_sys_base_t *base = &self->base;
    base->status.free_memory = esp_get_free_heap_size();
    base->status.lifetime = ciot_timer_now() - ciot_ntp_first_sync_time();
    xEventGroupWaitBits(self->event_group, CIOT_SYS_EVT_BIT_POOLING, pdTRUE, pdTRUE, pdMS_TO_TICKS(CIOT_SYS_DEFAULT_POOLING_INTERVAL_MS));
    return CIOT_ERR_OK;
}

ciot_err_t ciot_sys_set_event_bits(ciot_sys_t self, int event_bits)
{
    CIOT_ERR_NULL_CHECK(self);
    xEventGroupSetBits(self->event_group, event_bits);
    return CIOT_ERR_OK;
}

ciot_err_t ciot_sys_sleep(long ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
    return CIOT_ERR_OK;
}

ciot_err_t ciot_sys_restart(void)
{
    esp_restart();
    return CIOT_ERR_OK;
}

ciot_err_t ciot_sys_init_dfu(void)
{
    return CIOT_ERR_NOT_SUPPORTED;
}

void ciot_sys_log_run_time_stats(void)
{
    // char buffer[512];
    // vTaskGetRunTimeStats(buffer);
    // CIOT_LOGI(TAG, "%s", buffer);
}

#endif  //!CIOT_CONFIG_FEATURE_SYS == 1