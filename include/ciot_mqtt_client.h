/**
 * @file ciot_mqtt_client.h
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-12-11
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#ifndef __CIOT_MQTT_CLIENT__H__
#define __CIOT_MQTT_CLIENT__H__

#ifdef __cplusplus
extern "C" {
#endif

#include "ciot_config.h"
#include "ciot_types.h"
#include "ciot_iface.h"

/**
 * @brief Optional network timeout of the ESP-IDF MQTT client, in milliseconds.
 *
 * Not defined by default: the library does not set `.network.timeout_ms`, so
 * esp-mqtt's own default (10 s) applies. An application that needs another value
 * defines it in its own project (for example in its ciot custom config). It must be > 0.
 *
 * Bounds every connect, read and write; the DNS lookup of the broker host is not
 * covered (getaddrinfo uses the lwIP DNS timeouts). With a TLS broker it bounds the TCP connect
 * and each wait for the broker during the handshake, not the whole handshake: esp-mqtt
 * runs the handshake on a blocking socket, so the crypto time is not counted. Raise it
 * if the broker can take longer than this to answer one handshake step.
 *
 * When the connection makes no progress, a publish blocks the caller for about 1-2x
 * the timeout (waiting for the MQTT task, then its own write): up to about 20 s with
 * the 10 s default. Keep the caller's task watchdog above that. The limit applies to
 * each socket write, not to the whole publish: esp-mqtt keeps writing while each write
 * sends some bytes, so on a slow link that is still alive a publish can take longer.
 *
 * On ESP-IDF a write that times out inside ciot_mqtt_client_publish() aborts the
 * connection from the caller's task, with any timeout value: the MQTT_EVENT_DISCONNECTED
 * handling and the CIoT event chain run on that task, not on the MQTT task. Callers need
 * enough stack for it: on the PD gateway (ESP32-S3, app timeout 2000 ms) the publishing
 * task peaked at 3.69 KB on this path (about 2.96 KB in normal use), which overflowed a
 * 3584-byte stack.
 *
 * Memory after an abort: the socket is closed with unsent data, so lwIP keeps its PCB
 * (FIN_WAIT_1) and the queued data, up to CONFIG_LWIP_TCP_SND_BUF_DEFAULT, until it
 * stops retransmitting (CONFIG_LWIP_TCP_MAXRTX). Each abort also holds one of the
 * CONFIG_LWIP_MAX_ACTIVE_TCP PCBs for that time; when they are all in use, lwIP frees
 * the oldest FIN_WAIT_1 PCB for a new connection, so the limit on a link that drops
 * faster than lwIP frees them is heap, not PCBs.
 */
#if defined(CIOT_CONFIG_MQTT_CLIENT_NETWORK_TIMEOUT_MS) && CIOT_CONFIG_MQTT_CLIENT_NETWORK_TIMEOUT_MS <= 0
#error "CIOT_CONFIG_MQTT_CLIENT_NETWORK_TIMEOUT_MS must be > 0: ESP-IDF replaces 0 with its 10 s default (leave it undefined for that)"
#endif

typedef struct ciot_mqtt_client *ciot_mqtt_client_t;

#define CIOT_MQTT_CLIENT_TOPIC_SIZE sizeof(((ciot_mqtt_client_topics_cfg_t*)0)->pub)

typedef struct ciot_mqtt_client_event_data
{
    char topic[CIOT_MQTT_CLIENT_TOPIC_SIZE];
    uint8_t data[CIOT_CONFIG_MSG_SIZE];
} ciot_mqtt_client_event_data_t;

typedef struct ciot_mqtt_client_base
{
    ciot_iface_t iface;
    ciot_mqtt_client_cfg_t cfg;
    ciot_mqtt_client_status_t status;
    uint16_t data_rate_aux;
    char topic_pub[CIOT_MQTT_CLIENT_TOPIC_SIZE];
    char topic_sub[CIOT_MQTT_CLIENT_TOPIC_SIZE];
    uint16_t topic_len;
    bool process_all_topics;
} ciot_mqtt_client_base_t;

ciot_mqtt_client_t ciot_mqtt_client_new(void *handle);
ciot_err_t ciot_mqtt_client_init(ciot_mqtt_client_t self);
ciot_err_t ciot_mqtt_client_start(ciot_mqtt_client_t self, ciot_mqtt_client_cfg_t *cfg);
ciot_err_t ciot_mqtt_client_stop(ciot_mqtt_client_t self);
ciot_err_t ciot_mqtt_client_process_req(ciot_mqtt_client_t self, ciot_mqtt_client_req_t *req);
ciot_err_t ciot_mqtt_client_get_cfg(ciot_mqtt_client_t self, ciot_mqtt_client_cfg_t *cfg);
ciot_err_t ciot_mqtt_client_get_status(ciot_mqtt_client_t self, ciot_mqtt_client_status_t *status);
ciot_err_t ciot_mqtt_client_set_process_all_topics(ciot_mqtt_client_t self, bool process_all_topics);

ciot_err_t ciot_mqtt_client_sub(ciot_mqtt_client_t self, char *topic, int qos);

__attribute__((deprecated("Use ciot_mqtt_client_publish() instead.")))
ciot_err_t ciot_mqtt_client_pub(ciot_mqtt_client_t self, char *topic, uint8_t *data, int size, int qos);
ciot_err_t ciot_mqtt_client_publish(ciot_mqtt_client_t self, char *topic, uint8_t *data, int size, int qos, bool retain);

__attribute__((deprecated("Use ciot_mqtt_client_subtopic_publish() instead.")))
ciot_err_t ciot_mqtt_client_subtopic_pub(ciot_mqtt_client_t self, char *subtopic, int subtopic_len, uint8_t *data, int size, int qos);
ciot_err_t ciot_mqtt_client_subtopic_publish(ciot_mqtt_client_t self, char *subtopic, int subtopic_len, uint8_t *data, int size, int qos, bool retain);

ciot_err_t ciot_mqtt_client_subtopic_sub(ciot_mqtt_client_t self, char *subtopic, int subtopic_len, int qos);
ciot_err_t ciot_mqtt_client_send(ciot_mqtt_client_t self, uint8_t *data, int size);
ciot_err_t ciot_mqtt_client_set_topics(ciot_mqtt_client_t self, char *d2b, char *b2d);
ciot_err_t ciot_mqtt_client_set_subtopic(ciot_mqtt_client_t self, char *subtopic, int len);
ciot_err_t ciot_mqtt_client_update_data_rate(ciot_mqtt_client_t self, int bytes_sended);
ciot_mqtt_client_state_t ciot_mqtt_client_get_state(ciot_mqtt_client_t self);

ciot_err_t ciot_mqtt_client_set_last_will(ciot_mqtt_client_t self, ciot_mqtt_client_last_will_t *last_will);

ciot_err_t ciot_mqtt_client_base_start(ciot_mqtt_client_base_t *base, ciot_mqtt_client_cfg_t *cfg);

#ifdef __cplusplus
}
#endif

#endif  //!__CIOT_MQTT_CLIENT__H__
