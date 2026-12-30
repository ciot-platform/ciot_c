/**
 * @file ciot_sys.h
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-12-11
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#ifndef __CIOT_SYS__H__
#define __CIOT_SYS__H__

#ifdef __cplusplus
extern "C" {
#endif

#include "ciot_types.h"
#include "ciot_iface.h"

#define CIOT_SYS_EVT_BIT_POOLING 0x00000001
#define CIOT_SYS_DEFAULT_POOLING_INTERVAL_MS 100

typedef struct ciot_sys *ciot_sys_t;

/*
 * status.reset_reason and status.reset_count, per platform:
 *
 * ESP32 / ESP8266:
 * - reset_reason: esp_reset_reason_t of the last boot.
 * - reset_count: resets since the counter was last zeroed, kept in RTC RAM (RTC_NOINIT_ATTR) with a
 *   magic value. Zeroed on ESP_RST_POWERON and ESP_RST_SW, or when the magic is invalid (e.g. a first
 *   boot after power-on reported as brownout); then 1 is added. Read in ciot_sys_start.
 *
 * nRF52:
 * - reset_reason: raw NRF_POWER->RESETREAS mask (RESETPIN 0x1, DOG 0x2, SREQ 0x4, LOCKUP 0x8,
 *   OFF 0x10000, ...), interpreted by hw_type. Power-on and brownout leave it at 0. The register is
 *   cleared after the read, so each boot reports only its own cause.
 * - reset_count: every reset since power-on, software and pin resets included (unlike ESP32, where a
 *   software restart zeroes it). Zeroed when RESETREAS is 0 or the magic is invalid; then 1 is added.
 * - Both are read in ciot_sys_new, so they are filled even when the interface is never started.
 *   RESETREAS is read directly while the SoftDevice is disabled, and through sd_power_reset_reason_*
 *   when it is enabled.
 * - The counter (global ciot_sys_noinit, of type ciot_sys_noinit_t: uint32_t magic + uint32_t
 *   reset_count, 8 bytes, 4-byte aligned) is placed with CIOT_CONFIG_SYS_NOINIT_ATTR, by default
 *   __attribute__((section(".noinit"))). The application linker script must provide that section,
 *   NOLOAD, outside the RAM used by the bootloader and not zeroed by the startup code. The nRF5 SDK
 *   nrf_common.ld has no .noinit; without it GNU ld places the orphan section right after .bss, which
 *   a Secure DFU bootloader (low RAM up to its initial stack) overwrites on every boot. Suggested: a
 *   small NOINIT region carved from the top of RAM (reduce the RAM LENGTH), so the application stack
 *   ends below it. With the section in the wrong place the magic still guards against garbage, but
 *   the count stays at 1.
 *
 * info.build_id: value of CIOT_CONFIG_BUILD_ID, up to 23 letters, digits, dots, dashes, or underscores,
 * defined without quotes. The CMake projects and the nRF makefile set it from CIOT_BUILD_ID. Empty when
 * it is not defined.
 *
 * info.device_id: factory identifier of the chip, not changed by a reset or a new firmware. ESP32 and
 * ESP8266: the 6-byte base MAC address. nRF52: the 8 bytes of FICR DEVICEID. Empty on Windows and Linux.
 */

typedef struct ciot_sys_base
{
    ciot_iface_t iface;
    ciot_sys_cfg_t cfg;
    ciot_sys_status_t status;
    ciot_sys_info_t info;
} ciot_sys_base_t;

ciot_sys_t ciot_sys_new(void *handle);
ciot_err_t ciot_sys_init(ciot_sys_t self);
ciot_err_t ciot_sys_start(ciot_sys_t self, ciot_sys_cfg_t *cfg);
ciot_err_t ciot_sys_stop(ciot_sys_t self);
ciot_err_t ciot_sys_process_req(ciot_sys_t self, ciot_sys_req_t *req);
ciot_err_t ciot_sys_get_cfg(ciot_sys_t self, ciot_sys_cfg_t *cfg);
ciot_err_t ciot_sys_get_status(ciot_sys_t self, ciot_sys_status_t *status);
ciot_err_t ciot_sys_get_info(ciot_sys_t self, ciot_sys_info_t *info);
ciot_err_t ciot_sys_task(ciot_sys_t self);
ciot_err_t ciot_sys_set_event_bits(ciot_sys_t self, int event_bits);
ciot_err_t ciot_sys_sleep(long ms);
ciot_err_t ciot_sys_restart(void);
ciot_err_t ciot_sys_init_dfu(void);
uint32_t ciot_sys_get_lifetime(ciot_sys_t self);

void ciot_sys_log_run_time_stats(void);

#ifdef __cplusplus
}
#endif

#endif  //!__CIOT_SYS__H__