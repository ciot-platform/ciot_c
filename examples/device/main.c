/**
 * @file main.c
 * @author your name (you@domain.com)
 * @brief
 * @version 0.1
 * @date 2024-12-01
 *
 * @copyright Copyright (c) 2024
 *
 */

#include "main.h"
#include "ciot_storage_nvs.h"
#include "ciot_timer.h"
#include "../common/wifi_settings.h"

device_t self;

ciot_msg_data_t sys_cfg = {};

ciot_msg_data_t uart_cfg = {
    .which_type = CIOT_MSG_DATA_UART_TAG,
    .uart = {
        .which_type = CIOT_UART_DATA_CONFIG_TAG,
        .config = {
            .baud_rate = 115200,
            .num = 20,
            .gpio.rx = 16,
            .gpio.tx = 17,
        },
    },
};

ciot_msg_data_t mbus_uart_cfg = {
    .which_type = CIOT_MSG_DATA_UART_TAG,
    .uart = {
        .which_type = CIOT_UART_DATA_CONFIG_TAG,
        .config = {
            .baud_rate = 115200,
            .num = 50,
            .read_timeout = 250,
            .write_timeout = 250,
        },
    },
};

ciot_msg_data_t wifi_ap_cfg = {
    .which_type = CIOT_MSG_DATA_WIFI_TAG,
    .wifi = {
        .which_type = CIOT_WIFI_DATA_CONFIG_TAG,
        .config = {
            .type = CIOT_WIFI_TYPE_AP,
            .ssid = "CIOT ESP32 AP",
            .password = "admin123",
        },
    },
};

ciot_msg_data_t wifi_sta_cfg = {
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

ciot_msg_data_t http_server_cfg = {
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

ciot_msg_data_t http_client_cfg = {
    .which_type = CIOT_MSG_DATA_HTTP_CLIENT_TAG,
    .http_client = {
        .which_type = CIOT_HTTP_CLIENT_DATA_CONFIG_TAG,
        .config = {
            .url = "http://127.0.0.1:5050/v1/device",
            .method = CIOT_HTTP_METHOD_POST,
            .timeout = 5000,
        },
    },
};

ciot_msg_data_t mqtt_client_cfg = {
    .which_type = CIOT_MSG_DATA_MQTT_CLIENT_TAG,
    .mqtt_client = {
        .which_type = CIOT_MQTT_CLIENT_DATA_CONFIG_TAG,
        .config = {
            .client_id = "ciot/device/256848",
            .url = "mqtt://test.mosquitto.org:1883",
            .has_topics = true,
            .topics = {
                .pub = "ciot/device/pub",
                .sub = "ciot/device/sub",
            },
        },
    },
};

ciot_msg_data_t mbus_client_cfg = {
    .which_type = CIOT_MSG_DATA_MBUS_CLIENT_TAG,
    .mbus_client = {
        .which_type = CIOT_MBUS_CLIENT_DATA_CONFIG_TAG,
        .config = {
            .which_type = CIOT_MBUS_CLIENT_CFG_RTU_TAG,
            .rtu = {
                .server_id = 1,
                .has_serial_cfg = true,
                .serial_cfg = {
                    .baud_rate = 115200,
                    .num = 50,
                    .read_timeout = 250,
                    .write_timeout = 250,
                },
            },
            .timeout = 1000,
        },
    },
};

ciot_msg_data_t mbus_server_tcp_cfg = {
    .which_type = CIOT_MSG_DATA_MBUS_SERVER_TAG,
    .mbus_server = {
        .which_type = CIOT_MBUS_SERVER_DATA_CONFIG_TAG,
        .config = {
            .which_type = CIOT_MBUS_SERVER_CFG_TCP_TAG,
            .tcp = {
                .port = 15020,
                .max_connections = 1,
            },
        },
    },
};

ciot_msg_data_t ntp_cfg = {
    .which_type = CIOT_MSG_DATA_NTP_TAG,
    .ntp = {
        .which_type = CIOT_NTP_DATA_CONFIG_TAG,
        .config = {
            .server1 = "pool.ntp.org",
            .server2 = "time.google.com",
            .server3 = "gps.ntp.br",
        },
    },
};

ciot_msg_data_t gpio_cfg = {
    .which_type = CIOT_MSG_DATA_GPIO_TAG,
    .gpio = {
        .which_type = CIOT_GPIO_DATA_CONFIG_TAG,
        .config = {
            .pins_count = 2,
            .pins = {
                {
                    .num = 0,
                    .mode = CIOT_GPIO_MODE_INPUT
                },
                {
                    .num = 2,
                    .mode = CIOT_GPIO_MODE_OUTPUT,
                },
            },
        },
    },
};

static const char *TAG = "main";
static uint64_t mbus_probe_timer;
static bool mbus_probe_complete;

static void device_mbus_probe(void)
{
    ciot_mbus_client_status_t status;
    if (mbus_probe_complete || ciot_mbus_client_get_status(self.ifaces.mbus_client, &status) != CIOT_ERR_OK ||
        status.state != CIOT_MBUS_CLIENT_STATE_STARTED || !ciot_timer_compare(&mbus_probe_timer, 2))
    {
        return;
    }

    uint16_t register_value = 0;
    ciot_err_t err = ciot_mbus_client_read_holding_registers(
        self.ifaces.mbus_client, 0, 1, &register_value);
    CIOT_LOGI(TAG, "Modbus RTU probe server=1 register=0 value=%u err=%s",
              (unsigned)register_value, ciot_err_to_message(err));
    mbus_probe_complete = true;
}

static void device_start()
{
    // self.ifaces.storage = ciot_storage_nvs_new();

    self.ifaces.ciot = ciot_new();
    self.ifaces.list[DEVICE_IFACE_ID_CIOT] = (ciot_iface_t *)self.ifaces.ciot;
    self.ifaces.cfgs[DEVICE_IFACE_ID_CIOT] = NULL;

    self.ifaces.sys = ciot_sys_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_SYS] = (ciot_iface_t *)self.ifaces.sys;
    self.ifaces.cfgs[DEVICE_IFACE_ID_SYS] = NULL;

    CIOT_LOGI(TAG, "1 sys cfg %p", self.ifaces.cfgs[DEVICE_IFACE_ID_SYS]);

    self.ifaces.uart = ciot_uart_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_UART] = (ciot_iface_t *)self.ifaces.uart;
    self.ifaces.cfgs[DEVICE_IFACE_ID_UART] = &uart_cfg;

    // self.ifaces.wifi_ap = ciot_wifi_new(CIOT_WIFI_TYPE_AP);
    // self.ifaces.list[DEVICE_IFACE_ID_WIFI_AP] = (ciot_iface_t *)self.ifaces.wifi_ap;
    // self.ifaces.cfgs[DEVICE_IFACE_ID_WIFI_AP] = &wifi_ap_cfg;

    self.ifaces.wifi_sta = ciot_wifi_new(CIOT_WIFI_TYPE_STA);
    self.ifaces.list[DEVICE_IFACE_ID_WIFI_STA] = (ciot_iface_t *)self.ifaces.wifi_sta;
    self.ifaces.cfgs[DEVICE_IFACE_ID_WIFI_STA] = &wifi_sta_cfg;

    self.ifaces.http_server = ciot_http_server_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_HTTP_SERVER] = (ciot_iface_t *)self.ifaces.http_server;
    self.ifaces.cfgs[DEVICE_IFACE_ID_HTTP_SERVER] = &http_server_cfg;

    self.ifaces.mqtt_client = ciot_mqtt_client_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_MQTT_CLIENT] = (ciot_iface_t *)self.ifaces.mqtt_client;
    self.ifaces.cfgs[DEVICE_IFACE_ID_MQTT_CLIENT] = &mqtt_client_cfg;

    self.ifaces.ntp = ciot_ntp_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_NTP] = (ciot_iface_t *)self.ifaces.ntp;
    self.ifaces.cfgs[DEVICE_IFACE_ID_NTP] = &ntp_cfg;

    self.ifaces.gpio = ciot_gpio_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_GPIO] = (ciot_iface_t *)self.ifaces.gpio;
    self.ifaces.cfgs[DEVICE_IFACE_ID_GPIO] = &gpio_cfg;

    self.ifaces.mbus_uart = ciot_uart_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_MBUS_UART] = (ciot_iface_t *)self.ifaces.mbus_uart;
    self.ifaces.cfgs[DEVICE_IFACE_ID_MBUS_UART] = &mbus_uart_cfg;

    self.ifaces.http_client = ciot_http_client_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_HTTP_CLIENT] = (ciot_iface_t *)self.ifaces.http_client;
    self.ifaces.cfgs[DEVICE_IFACE_ID_HTTP_CLIENT] = &http_client_cfg;

    self.ifaces.mbus_client = ciot_mbus_client_new(CIOT_HANDLE, (ciot_iface_t *)self.ifaces.mbus_uart);
    self.ifaces.list[DEVICE_IFACE_ID_MBUS_CLIENT] = (ciot_iface_t *)self.ifaces.mbus_client;
    self.ifaces.cfgs[DEVICE_IFACE_ID_MBUS_CLIENT] = &mbus_client_cfg;

    ciot_mbus_data_t mbus_data = {
        .coils.values = self.mbus_data.coils,
        .coils.count = sizeof(self.mbus_data.coils) * 8,
        .regs.values = self.mbus_data.regs,
        .regs.count = sizeof(self.mbus_data.regs) / sizeof(self.mbus_data.regs[0]),
    };
    self.ifaces.mbus_socket = ciot_socket_new(CIOT_HANDLE);
    self.ifaces.list[DEVICE_IFACE_ID_MBUS_SOCKET] = (ciot_iface_t *)self.ifaces.mbus_socket;
    self.ifaces.cfgs[DEVICE_IFACE_ID_MBUS_SOCKET] = NULL;
    self.ifaces.mbus_server_tcp = ciot_mbus_server_new(CIOT_HANDLE, &mbus_data, (ciot_iface_t *)self.ifaces.mbus_socket);
    ciot_mbus_server_set_tcp_conn(self.ifaces.mbus_server_tcp, (ciot_iface_t *)self.ifaces.mbus_socket);
    self.ifaces.list[DEVICE_IFACE_ID_MBUS_SERVER_TCP] = (ciot_iface_t *)self.ifaces.mbus_server_tcp;
    self.ifaces.cfgs[DEVICE_IFACE_ID_MBUS_SERVER_TCP] = &mbus_server_tcp_cfg;

    self.decoder.handle = ciot_decoder_s_new(self.decoder.buf, sizeof(self.decoder.buf));
    ciot_iface_set_decoder((ciot_iface_t *)self.ifaces.uart, self.decoder.handle);

    ciot_cfg_t ciot_cfg = {
        .ifaces = {
            .list = self.ifaces.list,
            .cfgs = self.ifaces.cfgs,
            .count = DEVICE_IFACE_ID_COUNT,
        },
    };
    ciot_start(self.ifaces.ciot, &ciot_cfg);
}

static void device_task()
{
    ciot_task(self.ifaces.ciot);
    ciot_sys_task(self.ifaces.sys);
    ciot_uart_task(self.ifaces.uart);
    ciot_mbus_server_task(self.ifaces.mbus_server_tcp);
    device_mbus_probe();
}

int main(void)
{
    device_start();

    while (true)
    {
        device_task();
    }

    return 0;
}
