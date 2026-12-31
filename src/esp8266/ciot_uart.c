/**
 * @file ciot_uart.c
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-06-07
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#include "ciot_config.h"

#if CIOT_CONFIG_FEATURE_UART == 1 && defined(CIOT_PLATFORM_ESP8266)

#include <stdlib.h>
#include "ciot_uart.h"
#include "ciot_err.h"
#include "ciot_decoder.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/uart.h"
#include "esp8266/uart_register.h"

#ifndef CIOT_CONFIG_UART_RX_BUF_SIZE
#define CIOT_CONFIG_UART_RX_BUF_SIZE 256
#endif

#ifndef CIOT_CONFIG_UART_TX_BUF_SIZE
#define CIOT_CONFIG_UART_TX_BUF_SIZE 256
#endif

#ifndef CIOT_CONFIG_UART_QUEUE_SIZE
#define CIOT_CONFIG_UART_QUEUE_SIZE 10
#endif

#ifndef CIOT_CONFIG_UART_TASK_SIZE
#define CIOT_CONFIG_UART_TASK_SIZE 4096
#endif

#ifndef CIOT_CONFIG_UART_TASK_PRIO
#define CIOT_CONFIG_UART_TASK_PRIO (tskIDLE_PRIORITY + 1)
#endif

// The clock divider has 20 bits and its clock is UART_CLK_FREQ (80 MHz).
#define CIOT_UART_BAUD_RATE_MIN 77
#define CIOT_UART_BAUD_RATE_MAX 4500000

// Bytes in the hardware FIFO that raise RTS, when flow control is on.
#define CIOT_UART_RTS_THRESHOLD 120

// The chip routes each UART to fixed pins. Only UART 0 has a second choice.
#define CIOT_UART0_TX_PIN 1
#define CIOT_UART0_RX_PIN 3
#define CIOT_UART0_SWAP_TX_PIN 15
#define CIOT_UART0_SWAP_RX_PIN 13
#define CIOT_UART1_TX_PIN 2

// Event of this driver's own queue that tells the UART task to reset the decoder. It goes after the
// UART_DATA events already queued, so the bytes received before it are decoded first.
#define CIOT_UART_EVENT_DROP_RX_FRAME ((uart_event_type_t)UART_EVENT_MAX)

static const char *TAG = "ciot_uart";

struct ciot_uart
{
    ciot_uart_base_t base;
    QueueHandle_t queue;
    TaskHandle_t task;
    bool swapped;
};

static void ciot_uart_event_task(void *args);
static void ciot_uart_event_handler(ciot_uart_t self, uart_event_t *event);
static bool ciot_uart_is_swapped(const ciot_uart_cfg_t *cfg);
static ciot_err_t ciot_uart_check_cfg(const ciot_uart_cfg_t *cfg);
static ciot_err_t ciot_uart_get_params(const ciot_uart_cfg_t *cfg, uart_config_t *params);
static ciot_err_t ciot_uart_param_config(const ciot_uart_cfg_t *cfg);

ciot_uart_t ciot_uart_new(void *handle)
{
    ciot_uart_t self = calloc(1, sizeof(struct ciot_uart));
    ciot_uart_init(self);
    return self;
}

ciot_err_t ciot_uart_start(ciot_uart_t self, ciot_uart_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(cfg);
    ciot_uart_cfg_apply_limits(cfg);

    ciot_uart_base_t *base = &self->base;
    bool started = base->status.state == CIOT_UART_STATE_STARTED;

    if (started && base->cfg.num != cfg->num)
    {
        CIOT_LOGW(TAG, "Can't change UART number from %d to %d. Stop UART first", (int)base->cfg.num, (int)cfg->num);
        return CIOT_ERR_INVALID_STATE;
    }

    CIOT_LOGI(TAG, "num: %d", (int)cfg->num);

    if (cfg->has_gpio == false || started)
    {
        if (started)
        {
            CIOT_LOGW(TAG, "UART already started. GPIO settings will be ignored");
        }
        cfg->has_gpio = base->cfg.has_gpio;
        cfg->gpio = base->cfg.gpio;
    }

    // Reject what the driver can't take before touching the UART.
    CIOT_ERR_RETURN(ciot_uart_check_cfg(cfg));

    int num = cfg->num;
    if (!started)
    {
        esp_err_t err = uart_driver_install(num, CIOT_CONFIG_UART_RX_BUF_SIZE, CIOT_CONFIG_UART_TX_BUF_SIZE, CIOT_CONFIG_UART_QUEUE_SIZE, &self->queue, 0);
        if (err != ESP_OK)
        {
            CIOT_LOGE(TAG, "uart_driver_install failed: %s", esp_err_to_name(err));
            self->queue = NULL;
            return CIOT_ERR_FAIL;
        }
    }

    ciot_err_t err = ciot_uart_param_config(cfg);
    if (err != CIOT_ERR_OK)
    {
        if (!started)
        {
            uart_driver_delete(num);
            self->queue = NULL;
        }
        return err;
    }
    base->cfg = *cfg;

    if (started)
    {
        CIOT_LOGI(TAG, "UART already started");
    }
    else
    {
        self->swapped = ciot_uart_is_swapped(cfg);
        if (self->swapped)
        {
            uart_enable_swap();
        }
        if (base->iface.decoder)
        {
            // The UART task delivers the decoded frames: they must not share the event
            // buffer with the ifaces of other tasks.
            ciot_iface_alloc_event_buf(&base->iface);
            if (xTaskCreate(ciot_uart_event_task, "ciot_uart_task", CIOT_CONFIG_UART_TASK_SIZE, self, CIOT_CONFIG_UART_TASK_PRIO, &self->task) != pdPASS)
            {
                self->task = NULL;
                if (self->swapped)
                {
                    uart_disable_swap();
                }
                uart_driver_delete(num);
                self->queue = NULL;
                return CIOT_ERR_NO_MEMORY;
            }
        }
    }

    base->status.state = CIOT_UART_STATE_STARTED;
    ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STARTED);

    return CIOT_ERR_OK;
}

ciot_err_t ciot_uart_stop(ciot_uart_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_LOGI(TAG, "Stopping UART %d", (int)self->base.cfg.num);
    if (self->base.status.state == CIOT_UART_STATE_CLOSED)
    {
        CIOT_LOGW(TAG, "UART %d already stopped", (int)self->base.cfg.num);
        return CIOT_ERR_OK;
    }
    // The event task only exists for UARTs with a decoder: vTaskDelete(NULL) would
    // delete the caller instead. Delete it before the driver frees the queue it waits on,
    // unless stop runs in that task (e.g. from an event handler): then it ends last.
    TaskHandle_t task = self->task;
    bool in_task = task != NULL && task == xTaskGetCurrentTaskHandle();
    self->task = NULL;
    if (task != NULL && !in_task)
    {
        vTaskDelete(task);
    }
    // Closed before the driver goes away, so nothing sends through it any more.
    self->base.status.state = CIOT_UART_STATE_CLOSED;
    if (self->swapped)
    {
        uart_disable_swap();
        self->swapped = false;
    }
    uart_driver_delete(self->base.cfg.num);
    self->queue = NULL;
    ciot_iface_send_event_type(&self->base.iface, CIOT_EVENT_TYPE_STOPPED);
    if (in_task)
    {
        vTaskDelete(NULL);
    }
    return CIOT_ERR_OK;
}

ciot_err_t ciot_uart_task(ciot_uart_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    return CIOT_ERR_NOT_IMPLEMENTED;
}

ciot_err_t ciot_uart_send_bytes(ciot_uart_t self, uint8_t *bytes, int size)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(bytes);
    if (self->base.status.state != CIOT_UART_STATE_STARTED)
    {
        return CIOT_ERR_INVALID_STATE;
    }
    return uart_write_bytes(self->base.cfg.num, (const char *)bytes, size) == size ? CIOT_ERR_OK : CIOT_ERR_FAIL;
}

ciot_err_t ciot_uart_read_bytes(ciot_uart_t self, uint8_t *bytes, int size)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(bytes);
    if (self->base.status.state != CIOT_UART_STATE_STARTED)
    {
        return CIOT_ERR_INVALID_STATE;
    }
    int read = uart_read_bytes(self->base.cfg.num, bytes, size, pdMS_TO_TICKS(self->base.cfg.read_timeout));
    return read == size ? CIOT_ERR_OK : CIOT_ERR_TIMEOUT;
}

ciot_err_t ciot_uart_drop_rx_frame(ciot_uart_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    if (self->base.iface.decoder == NULL)
    {
        return CIOT_ERR_OK;
    }
    if (self->queue == NULL)
    {
        return CIOT_ERR_INVALID_STATE;
    }
    uart_event_t event = { .type = CIOT_UART_EVENT_DROP_RX_FRAME };
    return xQueueSendToBack(self->queue, &event, 0) == pdTRUE ? CIOT_ERR_OK : CIOT_ERR_BUSY;
}

size_t ciot_uart_available(ciot_uart_t self)
{
    if (self == NULL)
    {
        CIOT_ERR_LOG(TAG, CIOT_ERR_NULL_ARG);
        return 0;
    }
    size_t available = 0;
    if (self->base.status.state == CIOT_UART_STATE_STARTED)
    {
        uart_get_buffered_data_len(self->base.cfg.num, &available);
    }
    return available;
}

static void ciot_uart_event_task(void *args)
{
    ciot_uart_t self = (ciot_uart_t)args;
    uart_event_t event;

    while (true)
    {
        if (xQueueReceive(self->queue, &event, portMAX_DELAY))
        {
            ciot_uart_event_handler(self, &event);
        }
    }
}

static bool ciot_uart_is_swapped(const ciot_uart_cfg_t *cfg)
{
    return cfg->num == UART_NUM_0 && cfg->has_gpio && cfg->gpio.tx == CIOT_UART0_SWAP_TX_PIN && cfg->gpio.rx == CIOT_UART0_SWAP_RX_PIN;
}

static ciot_err_t ciot_uart_check_cfg(const ciot_uart_cfg_t *cfg)
{
    if (cfg->num >= UART_NUM_MAX)
    {
        CIOT_LOGE(TAG, "Invalid UART number: %d", (int)cfg->num);
        return CIOT_ERR_INVALID_ARG;
    }
    if (cfg->baud_rate < CIOT_UART_BAUD_RATE_MIN || cfg->baud_rate > CIOT_UART_BAUD_RATE_MAX)
    {
        CIOT_LOGE(TAG, "Invalid baud rate: %u (%d to %d)", (unsigned)cfg->baud_rate, CIOT_UART_BAUD_RATE_MIN, CIOT_UART_BAUD_RATE_MAX);
        return CIOT_ERR_INVALID_ARG;
    }
    if (cfg->mode != UART_MODE_UART)
    {
        CIOT_LOGE(TAG, "UART mode %u is not supported", (unsigned)cfg->mode);
        return CIOT_ERR_NOT_SUPPORTED;
    }
    if (cfg->has_gpio)
    {
        bool valid = cfg->num == UART_NUM_0
                         ? (cfg->gpio.tx == CIOT_UART0_TX_PIN && cfg->gpio.rx == CIOT_UART0_RX_PIN) || ciot_uart_is_swapped(cfg)
                         : cfg->gpio.tx == CIOT_UART1_TX_PIN;
        if (!valid)
        {
            CIOT_LOGE(TAG, "UART %d can't use tx:%d rx:%d", (int)cfg->num, (int)cfg->gpio.tx, (int)cfg->gpio.rx);
            return CIOT_ERR_INVALID_ARG;
        }
    }
    if (cfg->flow_control && (cfg->num != UART_NUM_0 || ciot_uart_is_swapped(cfg)))
    {
        // RTS shares its pin with the second TX pin of UART 0, and UART 1 has none.
        CIOT_LOGE(TAG, "Flow control needs UART 0 on its default pins");
        return CIOT_ERR_NOT_SUPPORTED;
    }

    uart_config_t params;
    return ciot_uart_get_params(cfg, &params);
}

static ciot_err_t ciot_uart_get_params(const ciot_uart_cfg_t *cfg, uart_config_t *params)
{
    *params = (uart_config_t){
        .baud_rate = cfg->baud_rate,
        .parity = cfg->parity,
        .flow_ctrl = cfg->flow_control ? UART_HW_FLOWCTRL_RTS : UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = CIOT_UART_RTS_THRESHOLD,
    };

    if (cfg->parity != UART_PARITY_DISABLE && cfg->parity != UART_PARITY_EVEN && cfg->parity != UART_PARITY_ODD)
    {
        CIOT_LOGE(TAG, "Invalid parity: %u", (unsigned)cfg->parity);
        return CIOT_ERR_INVALID_ARG;
    }

    switch (cfg->data_bits)
    {
    case CIOT_UART_DATA_BITS_8:
        params->data_bits = UART_DATA_8_BITS;
        break;
    case CIOT_UART_DATA_BITS_7:
        params->data_bits = UART_DATA_7_BITS;
        break;
    case CIOT_UART_DATA_BITS_6:
        params->data_bits = UART_DATA_6_BITS;
        break;
    case CIOT_UART_DATA_BITS_5:
        params->data_bits = UART_DATA_5_BITS;
        break;
    default:
        CIOT_LOGE(TAG, "Invalid data bits: %d", (int)cfg->data_bits);
        return CIOT_ERR_INVALID_ARG;
    }

    switch (cfg->stop_bits)
    {
    case CIOT_UART_STOP_BITS_1:
        params->stop_bits = UART_STOP_BITS_1;
        break;
    case CIOT_UART_STOP_BITS_1_5:
        params->stop_bits = UART_STOP_BITS_1_5;
        break;
    case CIOT_UART_STOP_BITS_2:
        params->stop_bits = UART_STOP_BITS_2;
        break;
    default:
        CIOT_LOGE(TAG, "Invalid stop bits: %d", (int)cfg->stop_bits);
        return CIOT_ERR_INVALID_ARG;
    }
    return CIOT_ERR_OK;
}

static ciot_err_t ciot_uart_param_config(const ciot_uart_cfg_t *cfg)
{
    uart_config_t params;
    CIOT_ERR_RETURN(ciot_uart_get_params(cfg, &params));

    esp_err_t err = uart_param_config(cfg->num, &params);
    if (err != ESP_OK)
    {
        CIOT_LOGE(TAG, "uart_param_config failed: %s", esp_err_to_name(err));
        return CIOT_ERR_INVALID_ARG;
    }
    // The SDK driver handles this interrupt, but does not enable it.
    if (cfg->parity != UART_PARITY_DISABLE)
    {
        uart_enable_intr_mask(cfg->num, UART_PARITY_ERR_INT_ENA_M);
    }
    else
    {
        uart_disable_intr_mask(cfg->num, UART_PARITY_ERR_INT_ENA_M);
    }
    return CIOT_ERR_OK;
}

// After a line error the bytes received so far are dropped, and so is the frame the decoder was
// reading: its rest is gone. Kept, it would take the next frame as its payload and lose it (e.g.
// the other side reset in the middle of a frame).
static void ciot_uart_drop_input(ciot_uart_t self, ciot_uart_error_t error)
{
    CIOT_LOGE(TAG, "UART %d line error: %d", (int)self->base.cfg.num, (int)error);
    self->base.status.error = error;
    uart_flush_input(self->base.cfg.num);
    xQueueReset(self->queue);
    ciot_decoder_reset(self->base.iface.decoder);
}

static void ciot_uart_event_handler(ciot_uart_t self, uart_event_t *event)
{
    ciot_uart_base_t *base = &self->base;

    switch (event->type)
    {
    case UART_DATA:
    {
        // The SDK drops an event when the queue is full, but keeps its bytes. So the last event in
        // the queue takes everything received, and an event may find its bytes already taken.
        uint8_t byte;
        while ((event->size > 0 || uxQueueMessagesWaiting(self->queue) == 0) &&
               uart_read_bytes(base->cfg.num, &byte, 1, 0) == 1)
        {
            if (event->size > 0)
            {
                event->size--;
            }
            ciot_iface_process_data(&base->iface, &byte, 1, CIOT_EVENT_TYPE_MSG);
        }
        break;
    }
    case UART_BUFFER_FULL:
        ciot_uart_drop_input(self, CIOT_UART_ERROR_BUFFER_FULL);
        break;
    case UART_FIFO_OVF:
        ciot_uart_drop_input(self, CIOT_UART_ERROR_FIFO_OVERFLOW);
        break;
    case UART_FRAME_ERR:
        ciot_uart_drop_input(self, CIOT_UART_ERROR_FRAME);
        break;
    case UART_PARITY_ERR:
        ciot_uart_drop_input(self, CIOT_UART_ERROR_PARITY);
        break;
    case CIOT_UART_EVENT_DROP_RX_FRAME:
        ciot_decoder_reset(base->iface.decoder);
        break;
    default:
        CIOT_LOGW(TAG, "unhandled event: %d", event->type);
        break;
    }
}

#endif // CIOT_CONFIG_FEATURE_UART == 1
