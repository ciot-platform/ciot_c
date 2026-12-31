/**
 * @file main.c
 * @brief Firmware for automated tests: registers the interfaces of the target and leaves their
 * configuration to the CIOT API.
 *
 * On the boards only the UART or USB port behind the USB connection starts, and on a computer only a local HTTP
 * server. An ESP32 build option also starts the Wi-Fi station and the HTTP server. See
 * docs/testbench.md.
 */

#include "ciot.h"
#include "ciot_decoder_s.h"
#include "ciot_gpio.h"
#include "ciot_sys.h"
#include "ciot_timer.h"
#include "ciot_uart.h"

#if TESTBENCH_NETWORK
#include "ciot_http_server.h"
#include "ciot_mqtt_client.h"
#include "ciot_ntp.h"
#include "ciot_wifi.h"
#if TESTBENCH_SOCKET
#include "ciot_http_client.h"
#include "ciot_mbus_server.h"
#include "ciot_socket.h"
#endif
#else
#include "ciot_ble.h"
#include "ciot_ble_adv.h"
#include "ciot_ble_scn.h"
#endif

#if TESTBENCH_ESP
#include "ciot_ota.h"
#include "ciot_storage_nvs.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define main app_main
#if TESTBENCH_ESP32
#include "ciot_eth.h"
#include "driver/uart.h"
#include "soc/uart_pins.h"
#endif
#elif TESTBENCH_USB
#include "ciot_usb.h"
#elif defined(CIOT_PLATFORM_NRF)
#include "boards.h"
#include "nrf_uart.h"
#else
#include "ciot_storage_fs.h"
#endif

#if CONFIG_TESTBENCH_NETWORK_AT_BOOT
#include "../common/wifi_settings.h"
#endif

#define FRAME_OVERHEAD 4

// Tests find an interface by its type in the Core info. The IDs differ between targets.
enum
{
    IFACE_CIOT,
    IFACE_SYS,
    IFACE_UART,
    IFACE_GPIO,
#if TESTBENCH_NETWORK
    IFACE_WIFI_STA,
    IFACE_HTTP_SERVER,
    IFACE_MQTT_CLIENT,
    IFACE_NTP,
#if TESTBENCH_SOCKET
    IFACE_HTTP_CLIENT,
    IFACE_SOCKET,
    IFACE_MBUS_SERVER,
#endif
#else
    IFACE_BLE,
    IFACE_BLE_SCN,
    IFACE_BLE_ADV,
#endif
#if TESTBENCH_ESP
    IFACE_WIFI_AP,
    IFACE_OTA,
#endif
#if CIOT_CONFIG_FEATURE_ETH
    IFACE_ETH,
#endif
#if TESTBENCH_USB
    IFACE_USB,
#endif
    IFACE_COUNT,
};

// The interface that carries the API at boot, on a board
#if TESTBENCH_USB
#define IFACE_API IFACE_USB
#else
#define IFACE_API IFACE_UART
#endif

static ciot_t ciot;
static ciot_sys_t sys;
static ciot_uart_t uart;
static ciot_gpio_t gpio;
static ciot_iface_t *ifaces[IFACE_COUNT];
static ciot_msg_data_t *cfgs[IFACE_COUNT];
static uint8_t frame[CIOT_CONFIG_MSG_SIZE + FRAME_OVERHEAD];

#if TESTBENCH_USB
static ciot_usb_t usb;
static ciot_msg_data_t usb_cfg = {
    .which_type = CIOT_MSG_DATA_USB_TAG,
    .usb = { .which_type = CIOT_USB_DATA_CONFIG_TAG },
};
#elif TESTBENCH_ESP || defined(CIOT_PLATFORM_NRF)
static ciot_msg_data_t uart_cfg = {
    .which_type = CIOT_MSG_DATA_UART_TAG,
    .uart = {
        .which_type = CIOT_UART_DATA_CONFIG_TAG,
        .config = {
            .num = 0,
            .has_gpio = true,
#if TESTBENCH_ESP32
            .baud_rate = 115200,
            .gpio = { .tx = U0TXD_GPIO_NUM, .rx = U0RXD_GPIO_NUM, .rts = UART_PIN_NO_CHANGE, .cts = UART_PIN_NO_CHANGE },
#elif TESTBENCH_ESP8266
            .baud_rate = 115200,
            .gpio = { .tx = 1, .rx = 3, .rts = -1, .cts = -1 },
#else
            // The nRF UART takes the register value instead of the baud rate.
            .baud_rate = NRF_UART_BAUDRATE_115200,
            .gpio = { .tx = TX_PIN_NUMBER, .rx = RX_PIN_NUMBER, .rts = -1, .cts = -1 },
#endif
        },
    },
};
#endif

#if CONFIG_TESTBENCH_NETWORK_AT_BOOT
static ciot_msg_data_t wifi_sta_cfg = {
    .which_type = CIOT_MSG_DATA_WIFI_TAG,
    .wifi = {
        .which_type = CIOT_WIFI_DATA_CONFIG_TAG,
        .config = {
            .type = CIOT_WIFI_TYPE_STA,
            .disabled = EXAMPLE_WIFI_STA_DISABLED,
            .ssid = EXAMPLE_WIFI_STA_SSID,
            .password = EXAMPLE_WIFI_STA_PASSWORD,
        },
    },
};
#endif

#if CONFIG_TESTBENCH_NETWORK_AT_BOOT || !(TESTBENCH_ESP || defined(CIOT_PLATFORM_NRF))
static ciot_msg_data_t http_server_cfg = {
    .which_type = CIOT_MSG_DATA_HTTP_SERVER_TAG,
    .http_server = {
        .which_type = CIOT_HTTP_SERVER_DATA_CONFIG_TAG,
        .config = {
            .address = "http://127.0.0.1",
            .route = "/v1/device",
            .port = 5050,
        },
    },
};
#endif

#if TESTBENCH_ESP
// The reset reason and count are only read when SYS starts.
static ciot_msg_data_t sys_cfg = {
    .which_type = CIOT_MSG_DATA_SYS_TAG,
    .sys = { .which_type = CIOT_SYS_DATA_CONFIG_TAG },
};
#endif

#if TESTBENCH_SOCKET
static ciot_socket_t tcp_socket;
static ciot_mbus_server_t mbus_server;
static uint8_t mbus_coils[4];
static uint16_t mbus_regs[32];
#endif

#if TESTBENCH_NETWORK
static void add_network_ifaces(void)
{
    ifaces[IFACE_WIFI_STA] = (ciot_iface_t *)ciot_wifi_new(CIOT_WIFI_TYPE_STA);
    ifaces[IFACE_HTTP_SERVER] = (ciot_iface_t *)ciot_http_server_new(CIOT_HANDLE);
    ifaces[IFACE_MQTT_CLIENT] = (ciot_iface_t *)ciot_mqtt_client_new(CIOT_HANDLE);
    ifaces[IFACE_NTP] = (ciot_iface_t *)ciot_ntp_new(CIOT_HANDLE);

#if TESTBENCH_SOCKET
    ifaces[IFACE_HTTP_CLIENT] = (ciot_iface_t *)ciot_http_client_new(CIOT_HANDLE);
    tcp_socket = ciot_socket_new(CIOT_HANDLE);
    ifaces[IFACE_SOCKET] = (ciot_iface_t *)tcp_socket;

    ciot_mbus_data_t data = {
        .coils = { .values = mbus_coils, .count = sizeof(mbus_coils) * 8 },
        .regs = { .values = mbus_regs, .count = sizeof(mbus_regs) / sizeof(mbus_regs[0]) },
    };
    mbus_server = ciot_mbus_server_new(CIOT_HANDLE, &data, ifaces[IFACE_SOCKET]);
    ciot_mbus_server_set_tcp_conn(mbus_server, ifaces[IFACE_SOCKET]);
    // TCP only: without this, an RTU config would use the socket as a UART.
    ((ciot_mbus_server_base_t *)mbus_server)->rtu_conn = NULL;
    ifaces[IFACE_MBUS_SERVER] = (ciot_iface_t *)mbus_server;
#endif

#if TESTBENCH_ESP
    ifaces[IFACE_WIFI_AP] = (ciot_iface_t *)ciot_wifi_new(CIOT_WIFI_TYPE_AP);
    // Creating it starts an open access point. The AP config turns the mode on again.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ifaces[IFACE_OTA] = (ciot_iface_t *)ciot_ota_new(CIOT_HANDLE);
#endif
#if CIOT_CONFIG_FEATURE_ETH
    ifaces[IFACE_ETH] = (ciot_iface_t *)ciot_eth_new(CIOT_HANDLE);
#endif
}
#else
static ciot_ble_scn_t ble_scn;

static void add_ble_ifaces(void)
{
    ciot_ble_t ble = ciot_ble_new(CIOT_HANDLE);
    ble_scn = ciot_ble_scn_new(CIOT_HANDLE);
    ciot_ble_ifaces_t children = { .scn = ble_scn, .adv = ciot_ble_adv_new(CIOT_HANDLE) };
    ciot_ble_set_ifaces(ble, &children);
    ifaces[IFACE_BLE] = (ciot_iface_t *)ble;
    ifaces[IFACE_BLE_SCN] = (ciot_iface_t *)children.scn;
    ifaces[IFACE_BLE_ADV] = (ciot_iface_t *)children.adv;
}
#endif

#if TESTBENCH_ESP32 && !CONFIG_TESTBENCH_NETWORK_AT_BOOT
// The console writes straight to the UART FIFO and could cut a CIOT frame in half. Each write to the
// UART driver goes out whole, so every log line is handed to it in a single write. The start character
// of a frame is replaced, so a receiver does not take log text for a frame. The panic handler does not
// use this path and still prints.
static int write_log(const char *format, va_list args)
{
    if (!uart_is_driver_installed(UART_NUM_0))
    {
        return vprintf(format, args);
    }
    char line[256];
    int size = vsnprintf(line, sizeof(line), format, args);
    if (size >= (int)sizeof(line))
    {
        size = sizeof(line) - 1;
        line[size - 1] = '\n';
    }
    for (int i = 0; i < size; i++)
    {
        if (line[i] == CIOT_DECODER_S_START_CH)
        {
            line[i] = '(';
        }
    }
    return size > 0 ? uart_write_bytes(UART_NUM_0, line, size) : size;
}
#endif

#if TESTBENCH_ESP8266
// The same, for an SDK that writes its log one character at a time and holds a lock during each entry.
static int write_log_char(int c)
{
    static char line[256];
    static int size;
    ciot_uart_status_t status = { 0 };

    if (uart != NULL)
    {
        ciot_uart_get_status(uart, &status);
    }
    if (status.state != CIOT_UART_STATE_STARTED)
    {
        size = 0;
        return putchar(c);
    }
    if (c == '\n' || size < (int)sizeof(line) - 1)
    {
        line[size++] = c == CIOT_DECODER_S_START_CH ? '(' : c;
    }
    if (c == '\n')
    {
        ciot_uart_send_bytes(uart, (uint8_t *)line, size);
        size = 0;
    }
    return c;
}
#endif

static void start(void)
{
    ciot_storage_t storage = NULL;

#if TESTBENCH_ESP
#if TESTBENCH_ESP8266
    esp_log_set_putchar(write_log_char);
#elif !CONFIG_TESTBENCH_NETWORK_AT_BOOT
    // With the network, the log stays on the console, which also reaches the native USB port.
    esp_log_set_vprintf(write_log);
#endif
    storage = ciot_storage_nvs_new();
#elif defined(CIOT_PLATFORM_NRF)
    ciot_timer_start(&(ciot_timer_cfg_t){ 0 });
#else
    storage = ciot_storage_fs_new();
#endif

    ciot = ciot_new();
    sys = ciot_sys_new(CIOT_HANDLE);
    uart = ciot_uart_new(CIOT_HANDLE);
    gpio = ciot_gpio_new(CIOT_HANDLE);
    ifaces[IFACE_CIOT] = (ciot_iface_t *)ciot;
    ifaces[IFACE_SYS] = (ciot_iface_t *)sys;
    ifaces[IFACE_UART] = (ciot_iface_t *)uart;
    ifaces[IFACE_GPIO] = (ciot_iface_t *)gpio;
#if TESTBENCH_USB
    usb = ciot_usb_new(CIOT_HANDLE);
    ifaces[IFACE_USB] = (ciot_iface_t *)usb;
#endif
    ciot_iface_set_decoder(ifaces[IFACE_API], ciot_decoder_s_new(frame, sizeof(frame)));
#if CIOT_CONFIG_FEATURE_IFACE_LOGGER
    ciot_logger_init(ifaces[IFACE_API]);
#endif

#if TESTBENCH_NETWORK
    add_network_ifaces();
#else
    add_ble_ifaces();
#endif

#if TESTBENCH_ESP
    cfgs[IFACE_SYS] = &sys_cfg;
#endif
#if TESTBENCH_USB
    cfgs[IFACE_USB] = &usb_cfg;
#elif TESTBENCH_ESP || defined(CIOT_PLATFORM_NRF)
    cfgs[IFACE_UART] = &uart_cfg;
#else
    cfgs[IFACE_HTTP_SERVER] = &http_server_cfg;
#endif
#if CONFIG_TESTBENCH_NETWORK_AT_BOOT
    cfgs[IFACE_WIFI_STA] = &wifi_sta_cfg;
    cfgs[IFACE_HTTP_SERVER] = &http_server_cfg;
#endif

    ciot_cfg_t cfg = {
        .storage = storage,
        .ifaces = { .list = ifaces, .cfgs = cfgs, .count = IFACE_COUNT },
    };
    ciot_start(ciot, &cfg);
}

static void task(void)
{
    ciot_task(ciot);
#if TESTBENCH_ESP
    // Otherwise the SYS task waits 100 ms in every loop.
    ciot_sys_set_event_bits(sys, CIOT_SYS_EVT_BIT_POOLING);
#endif
    ciot_sys_task(sys);
    ciot_uart_task(uart);
#if TESTBENCH_USB
    ciot_usb_task(usb);
#endif
    ciot_gpio_task(gpio);
#if TESTBENCH_SOCKET
    // The Modbus server uses the same socket, but only runs it after its own TCP config.
    ciot_socket_task(tcp_socket);
    ciot_mbus_server_task(mbus_server);
#endif
#if !TESTBENCH_NETWORK
    ciot_ble_scn_task(ble_scn);
#endif
}

int main(void)
{
    start();

    while (true)
    {
        task();
#if TESTBENCH_ESP
        // One tick, so the idle task runs. Mongoose and the nRF52 SYS task already wait by themselves.
        vTaskDelay(1);
#endif
    }

    return 0;
}
