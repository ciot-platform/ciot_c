/**
 * @file ciot_custom_config.h
 * @brief CIOT features of the testbench firmware, for every target it supports.
 */

#ifndef __CIOT_CUSTOM_CONFIG__H__
#define __CIOT_CUSTOM_CONFIG__H__

#include "ciot_serializer_pb.h"

// The SYS info field holds 15 characters.
#if defined(CIOT_PLATFORM_ESP32)
#define CIOT_CONFIG_HARDWARE_NAME "tb-" CONFIG_IDF_TARGET
#elif defined(CIOT_PLATFORM_ESP8266)
#define CIOT_CONFIG_HARDWARE_NAME "tb-esp8266"
#elif defined(NRF52840_XXAA)
#define CIOT_CONFIG_HARDWARE_NAME "tb-nrf52840"
#elif defined(CIOT_PLATFORM_NRF)
#define CIOT_CONFIG_HARDWARE_NAME "tb-nrf52"
#elif defined(CIOT_PLATFORM_WIN)
#define CIOT_CONFIG_HARDWARE_NAME "tb-windows"
#else
#define CIOT_CONFIG_HARDWARE_NAME "tb-linux"
#endif
#define CIOT_CONFIG_APP_VER 0, 1, 0

// nRF52 has no network, and the other targets have no BLE driver.
#if defined(CIOT_PLATFORM_NRF)
#define TESTBENCH_NETWORK 0
#else
#define TESTBENCH_NETWORK 1
#endif

#if defined(CIOT_PLATFORM_ESP32)
#define TESTBENCH_ESP32 1
#else
#define TESTBENCH_ESP32 0
#endif

#if defined(CIOT_PLATFORM_ESP8266)
#define TESTBENCH_ESP8266 1
#else
#define TESTBENCH_ESP8266 0
#endif

#define TESTBENCH_ESP (TESTBENCH_ESP32 || TESTBENCH_ESP8266)

// ESP8266 has no HTTP client and no socket driver.
#define TESTBENCH_SOCKET (TESTBENCH_NETWORK && !TESTBENCH_ESP8266)

// The nRF52840 dongle has no UART connection to the computer, so its API is on the USB CDC port.
#if defined(BOARD_PCA10059)
#define TESTBENCH_USB 1
// P0.19 is wired to the reset pin, and only a pin reset starts the USB bootloader of the board.
#define CIOT_CONFIG_SYS_DFU_RESET_PIN 19
#else
#define TESTBENCH_USB 0
#endif

#if TESTBENCH_ESP32 && defined(CONFIG_IDF_TARGET_ESP32)
#define CIOT_CONFIG_FEATURE_ETH 1
#else
#define CIOT_CONFIG_FEATURE_ETH 0
#endif

#define CIOT_CONFIG_FEATURE_SYS 1
#define CIOT_CONFIG_FEATURE_UART 1
#define CIOT_CONFIG_FEATURE_GPIO 1
#define CIOT_CONFIG_FEATURE_TIMER 1
#define CIOT_CONFIG_FEATURE_STORAGE 1
#define CIOT_CONFIG_FEATURE_SERIALIZER 1

#define CIOT_CONFIG_FEATURE_TCP TESTBENCH_NETWORK
#define CIOT_CONFIG_FEATURE_WIFI TESTBENCH_NETWORK
#define CIOT_CONFIG_FEATURE_HTTP_CLIENT TESTBENCH_SOCKET
#define CIOT_CONFIG_FEATURE_HTTP_SERVER TESTBENCH_NETWORK
#define CIOT_CONFIG_FEATURE_MQTT_CLIENT TESTBENCH_NETWORK
#define CIOT_CONFIG_FEATURE_NTP TESTBENCH_NETWORK
#define CIOT_CONFIG_FEATURE_SOCKET TESTBENCH_SOCKET
#define CIOT_CONFIG_FEATURE_MBUS_SERVER TESTBENCH_SOCKET
#define CIOT_CONFIG_FEATURE_OTA TESTBENCH_ESP

#define CIOT_CONFIG_FEATURE_BLE (!TESTBENCH_NETWORK)
#define CIOT_CONFIG_FEATURE_BLE_SCN (!TESTBENCH_NETWORK)
#define CIOT_CONFIG_FEATURE_BLE_ADV (!TESTBENCH_NETWORK)

#define CIOT_CONFIG_FEATURE_MBUS_CLIENT 0
#define CIOT_CONFIG_FEATURE_PWM 0
#define CIOT_CONFIG_FEATURE_USB TESTBENCH_USB
#define CIOT_CONFIG_FEATURE_DFU 0
#define CIOT_CONFIG_FEATURE_CRYPT 0

#define CIOT_CONFIG_MSG_SIZE 256
#define CIOT_CONFIG_URL_SIZE 48
#define CIOT_CONFIG_MQTT_TOPIC_SIZE 48

#if defined(CIOT_PLATFORM_NRF)
#define CIOT_CONFIG_LOG_LEVEL CIOT_LOG_LEVEL_WARNING
// Without this feature the logs go to printf, which has no output on this target.
#define CIOT_CONFIG_FEATURE_IFACE_LOGGER 1
#define CIOT_CONFIG_LOGGER_LOG_CIOT_MSG
#define CIOT_CONFIG_UART_TX_BUF_SIZE 1024
#else
#define CIOT_CONFIG_LOG_LEVEL CIOT_LOG_LEVEL_INFO
// The UART carries logs as well as CIOT frames.
#if TESTBENCH_ESP8266
// The whole chip has about 80 KB for data.
#define CIOT_CONFIG_UART_RX_BUF_SIZE 512
#define CIOT_CONFIG_UART_TX_BUF_SIZE 1024
#else
#define CIOT_CONFIG_UART_RX_BUF_SIZE 1024
#define CIOT_CONFIG_UART_TX_BUF_SIZE 2048
#endif
#define CIOT_CONFIG_UART_TASK_SIZE 6144
#endif

#define ciot_serializer_to_bytes ciot_serializer_pb_to_bytes
#define ciot_serializer_from_bytes ciot_serializer_pb_from_bytes

#endif  //!__CIOT_CUSTOM_CONFIG__H__
