/**
 * @file ciot.c
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-12-09
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#include <stdlib.h>

#include "ciot.h"
#include "ciot_log.h"
#include "ciot_timer.h"
#include "ciot_serializer_pb.h"

// Short critical sections around the flags that guard the direct dispatch buffer and the event
// slot (see ciot_flag_lock).
#if CIOT_CONFIG_DIRECT_MSG != 1 && CIOT_CONFIG_EVENT_SLOT != 1
// Not used
#elif defined(CIOT_PLATFORM_NRF)
#include "app_util_platform.h"
#define CIOT_CORE_CRITICAL_ENTER() CRITICAL_REGION_ENTER()
#define CIOT_CORE_CRITICAL_EXIT() CRITICAL_REGION_EXIT()
#elif defined(CIOT_PLATFORM_ESP32)
#include "freertos/FreeRTOS.h"
static portMUX_TYPE ciot_core_mux = portMUX_INITIALIZER_UNLOCKED;
#define CIOT_CORE_CRITICAL_ENTER() portENTER_CRITICAL(&ciot_core_mux)
#define CIOT_CORE_CRITICAL_EXIT() portEXIT_CRITICAL(&ciot_core_mux)
#elif defined(CIOT_PLATFORM_ESP8266)
#include "freertos/FreeRTOS.h"
#define CIOT_CORE_CRITICAL_ENTER() portENTER_CRITICAL()
#define CIOT_CORE_CRITICAL_EXIT() portEXIT_CRITICAL()
#endif

#ifndef CIOT_CONFIG_START_TIMEOUT_SECS
#define CIOT_CONFIG_START_TIMEOUT_SECS 5
#endif

#ifndef CIOT_CONFIG_BUSY_TIMEOUT_SECS
#define CIOT_CONFIG_BUSY_TIMEOUT_SECS 30
#endif

static const char *TAG = "ciot";

static ciot_err_t ciot_starting_task(ciot_t self);
static ciot_err_t ciot_busy_task(ciot_t self);
static ciot_err_t ciot_set_iface_list(ciot_t self, ciot_iface_t *ifaces[], int count);
static ciot_err_t ciot_bytes_received(ciot_iface_t *sender, uint8_t *bytes, int size, ciot_event_t *dst);
static void ciot_log_received_msg(ciot_msg_t *msg);
static bool ciot_msg_is_custom(ciot_msg_t *msg);
#if CIOT_CONFIG_DIRECT_MSG == 1
static bool ciot_msg_needs_receiver(ciot_iface_t *sender, ciot_msg_t *msg);
static ciot_err_t ciot_process_direct_msg(ciot_t self, ciot_iface_t *sender, ciot_event_t *event);
#endif
static void ciot_dispatch_msg(ciot_t self, ciot_iface_t *sender, ciot_event_t *event);
static ciot_err_t ciot_iface_event_handler(ciot_iface_t *sender, ciot_event_t *event, void *event_args);
static ciot_err_t ciot_reject_busy(ciot_t self, ciot_iface_t *sender, ciot_event_t *event);
#if CIOT_CONFIG_DIRECT_MSG == 1 || CIOT_CONFIG_EVENT_SLOT == 1
static bool ciot_flag_lock(volatile bool *flag);
static void ciot_flag_unlock(volatile bool *flag);
#endif
#if CIOT_CONFIG_EVENT_SLOT == 1
static bool ciot_flag_get(volatile bool *flag);
static void ciot_flag_set(volatile bool *flag);
static ciot_err_t ciot_event_slot_put(ciot_t self, ciot_iface_t *sender, ciot_event_t *event);
static void ciot_event_slot_task(ciot_t self);
#endif

#ifdef CIOT_MG_ENABLED
struct mg_mgr mg;
#endif

ciot_t ciot_new(void)
{
    ciot_t self = calloc(1, sizeof(struct ciot));
    self->iface.ptr = self;
    ciot_init(self);
    #ifdef CIOT_MG_ENABLED
    mg_mgr_init(CIOT_HANDLE);
    #endif
    uint8_t version[] = { CIOT_VER };
    memcpy(self->info.version, version, sizeof(self->info.version));
    return self;
}

ciot_err_t ciot_start(ciot_t self, ciot_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self)
    CIOT_ERR_NULL_CHECK(cfg);
    if (self->status.state != CIOT_STATE_IDLE &&
        self->status.state != CIOT_STATE_STARTED)
    {
        CIOT_LOGE(TAG, "ciot core incorrect state");
        return CIOT_ERR_INVALID_STATE;
    }
    self->ifaces.cfgs = cfg->ifaces.cfgs;
    self->storage = cfg->storage;
    ciot_set_iface_list(self, cfg->ifaces.list, cfg->ifaces.count);
    self->starter.timer = 0;
    self->starter.iface_id = 0;
    self->starter.waiting_result = false;
    self->receiver.timeout_timer = 0;
    self->status.state = CIOT_STATE_STARTING;
    CIOT_LOGI(TAG, "CIOT_STATE_STARTING");
    return CIOT_ERR_OK;
}

ciot_err_t ciot_stop(ciot_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    self->status.state = CIOT_STATE_IDLE;
    self->receiver.timeout_timer = 0;
    CIOT_LOGV(TAG, "CIOT_STATE_IDLE");
    return CIOT_ERR_OK;
}

ciot_err_t ciot_task(ciot_t self)
{
    #ifdef CIOT_MG_ENABLED
    mg_mgr_poll(CIOT_HANDLE, CIOT_CONFIG_MG_POOL_INTERVAL_MS);
    #endif
    
    CIOT_ERR_NULL_CHECK(self);

#if CIOT_CONFIG_EVENT_SLOT == 1
    ciot_event_slot_task(self);
#endif
    
    switch (self->status.state)
    {
    case CIOT_STATE_STARTING:
        ciot_starting_task(self);
        break;
    case CIOT_STATE_BUSY:
    case CIOT_STATE_PENDING_EVENT:
        ciot_busy_task(self);
        break;
    default:
        break;
    }

    return CIOT_ERR_OK;
}

ciot_err_t ciot_get_cfg(ciot_t self, ciot_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(cfg);
    *cfg = self->cfg;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_get_status(ciot_t self, ciot_status_t *status)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(status);
    *status = self->status;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_get_info(ciot_t self, ciot_info_t *info)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(info);
    *info = self->info;
    return CIOT_ERR_OK;
}

ciot_err_t ciot_delete_cfg(ciot_t self, ciot_iface_info_t *iface)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(self->storage);
    CIOT_ERR_VALUE_CHECK(iface->type, self->ifaces.list[iface->id]->info.type, CIOT_ERR_INVALID_TYPE);
    char filename[16];
    sprintf(filename, CIOT_CONFIG_IFACE_CFG_FILENAME_MASK, (int)iface->id);
    CIOT_LOGI(TAG, "Deleting configuration: %s file: %s", ciot_iface_type_to_str(iface->type), filename);
    return self->storage->remove(self->storage, filename);
}

ciot_err_t ciot_save_cfg(ciot_t self, ciot_iface_info_t *iface)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(self->storage);
    char filename[16];
    sprintf(filename, CIOT_CONFIG_IFACE_CFG_FILENAME_MASK, (int)iface->id);
    ciot_iface_t *iface_instance = self->ifaces.list[iface->id];
    ciot_msg_t *msg = calloc(1, sizeof(ciot_msg_t));
    CIOT_ERR_MEMORY_CHECK(msg);
    msg->has_iface = true;
    msg->iface = iface_instance->info;
    msg->has_data = true;
    msg->data.which_type = CIOT_MSG_DATA_GET_DATA_TAG;
    msg->data.get_data.type = CIOT_DATA_TYPE_CONFIG;
    CIOT_ERR_RETURN(iface_instance->get_data(iface_instance, &msg->data));
    ciot_err_t err = ciot_storage_save_data(self->storage, filename, &msg->data);
    free(msg);
    return err;
}

ciot_err_t ciot_load_cfg(ciot_t self, ciot_iface_info_t *iface, ciot_msg_data_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(self->storage);
    char filename[16];
    sprintf(filename, CIOT_CONFIG_IFACE_CFG_FILENAME_MASK, (int)iface->id);
    return ciot_storage_load_data(self->storage, filename, cfg);
}

ciot_err_t ciot_get_ifaces_info(ciot_t self, ciot_info_t *info)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(info);
    const size_t capacity = sizeof(info->ifaces) / sizeof(info->ifaces[0]);
    info->ifaces_count = self->ifaces.count < capacity ? self->ifaces.count : capacity;
    for (size_t i = 0; i < info->ifaces_count; i++)
    {
        if(self->ifaces.list[i] != NULL)
        {
            info->ifaces[i] = self->ifaces.list[i]->info.type;
        }
    }
    return CIOT_ERR_OK;
}

ciot_err_t ciot_delete_all(ciot_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(self->storage);
    for (int i = 0; i < self->ifaces.count; i++)
    {
        char filename[32];
        sprintf(filename, CIOT_CONFIG_IFACE_CFG_FILENAME_MASK, i);
        ciot_err_t err = self->storage->remove(self->storage, filename);
        CIOT_LOGI(TAG, "Deleting configuration file: %s", filename);
        if(err != CIOT_ERR_OK) {
            CIOT_LOGI(TAG, "iface %d cfg file not deleted. reason: %s", 
                i,
                ciot_err_to_message(err));
        }
    }
    return CIOT_ERR_OK;
}

bool ciot_cfg_exists(ciot_t self, uint8_t iface_id)
{
    if(self == NULL) return false;
    if(self->storage == NULL) return false;
    if(iface_id >= self->ifaces.count) return false;
    char filename[18];
    int size = 0;
    sprintf(filename, CIOT_CONFIG_IFACE_CFG_FILENAME_MASK, iface_id);
    self->storage->read_bytes(self->storage, filename, NULL, &size);
    return size > 0;
}

const char *ciot_event_to_str(ciot_event_t *event)
{
    if(event == NULL) return NULL;

    switch (event->type)
    {
        case CIOT_EVENT_TYPE_UNKNOWN:
            return "EVENT_UNKNOWN";
        case CIOT_EVENT_TYPE_DATA:
            return "EVENT_DATA";
        case CIOT_EVENT_TYPE_STARTED:
            return "EVENT_STARTED";
        case CIOT_EVENT_TYPE_STOPPED:
            return "EVENT_STOPPED";
        case CIOT_EVENT_TYPE_ERROR:
            return "EVENT_ERROR";
        case CIOT_EVENT_TYPE_MSG:
            return "EVENT_MSG";
        case CIOT_EVENT_TYPE_DONE:
            return "EVENT_DONE";
        case CIOT_EVENT_TYPE_STATE_CHANGED:
            return "EVENT_STATE_CHANGED";
        case CIOT_EVENT_TYPE_INTERNAL:
            return "EVENT_INTERNAL";
        case CIOT_EVENT_TYPE_CUSTOM:
            return "EVENT_CUSTOM";
        default:
            return "DEFAULT";
    }
}

static ciot_err_t ciot_starting_task(ciot_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(self->ifaces.list);

    ciot_starter_t *starter = &self->starter;
    ciot_receiver_t *receiver = &self->receiver;

    if (self->ifaces.count == 1)
    {
        return CIOT_ERR_OK;
    }

    if (starter->waiting_result)
    {
        if (receiver->sender != NULL &&
            ciot_iface_event_is_ack(receiver->event.type) &&
            starter->iface_id == receiver->sender->info.id)
        {
            CIOT_LOGI(TAG, "Interface [%lu]:%s evt %s received", (long unsigned int)receiver->sender->info.id, ciot_iface_to_str(receiver->sender), ciot_event_to_str(&receiver->event));
            if(self->iface.event_handler != NULL)
            {
                self->iface.event_handler(receiver->sender, &receiver->event, self->iface.event_args);
            }
            starter->iface_id++;
            starter->waiting_result = false;
        }
        else if (ciot_timer_compare(&starter->timer, CIOT_CONFIG_START_TIMEOUT_SECS))
        {
            CIOT_LOGE(TAG, "Interface [%lu]:%s Timeout", (long unsigned int)starter->iface_id, ciot_iface_to_str(self->ifaces.list[starter->iface_id]));
            starter->iface_id++;
            starter->waiting_result = false;
        }
    }
    else
    {
        uint8_t id = starter->iface_id;
        if(self->iface.info.id == id)
        {
            starter->iface_id++;
            id++;
        }

        ciot_iface_t *iface = self->ifaces.list[id];
        ciot_msg_t msg = { 0 };

        if(iface == NULL)
        {
            CIOT_LOGI(TAG, "Interface %d is null. Skipping...", id);
            starter->iface_id++;
        }
        else
        {
            if(self->storage != NULL)
            {
                ciot_load_cfg(self, &iface->info, &msg.data);
                if(msg.data.which_type != 0)
                {
                    CIOT_LOGI(TAG, "Loading cfg into interface %s", ciot_iface_to_str(iface));
                }
            }

            if(msg.data.which_type == 0 && self->ifaces.cfgs[id] != NULL)
            {
                CIOT_LOGI(TAG, "Loading static configuration into interface %s", ciot_iface_to_str(iface));
                msg.data = *self->ifaces.cfgs[id];
            }

            if(msg.data.which_type != 0)
            {
                ciot_err_t err = iface->process_data(iface, &msg.data);
                if (err == CIOT_ERR_OK)
                {
                    ciot_timer_init(&starter->timer, CIOT_CONFIG_START_TIMEOUT_SECS);
                    starter->waiting_result = true;
                }
                else
                {
                    CIOT_LOGE(TAG, "Interface [%u]:%s cannot start. Error: %s[%u]", id, ciot_iface_to_str(iface), ciot_err_to_message(err), err);
                    starter->iface_id++;
                }
            }
            else
            {
                CIOT_LOGI(TAG, "Interface [%u]:%s with null configuration not started.", id, ciot_iface_to_str(iface));
                starter->iface_id++;
            }
        }
    }

    if (starter->iface_id == self->ifaces.count)
    {
        self->status.state = CIOT_STATE_STARTED;
        CIOT_LOGI(TAG, "CIoT started. ciot ver: %d.%d.%d.%d", CIOT_VER);
        ciot_iface_send_event_type(&self->iface, CIOT_EVENT_TYPE_STARTED);
    }

    return CIOT_ERR_OK;
}

static ciot_err_t ciot_busy_task(ciot_t self)
{
    CIOT_LOGI(TAG, "ciot is busy...");

    ciot_receiver_t *receiver = &self->receiver;

    if(ciot_timer_now() > receiver->timeout_timer)
    {
        CIOT_LOGE(TAG, "ciot busy task timeout");
        self->status.state = CIOT_STATE_STARTED;
        return CIOT_ERR_TIMEOUT;
    }

    if(self->status.state == CIOT_STATE_PENDING_EVENT && self->receiver.event.msg.iface.id < self->ifaces.count)
    {
        receiver->sender = self->ifaces.list[self->receiver.event.msg.iface.id];
        self->status.state = CIOT_STATE_BUSY;
        receiver->timeout_timer = ciot_timer_now() + CIOT_CONFIG_BUSY_TIMEOUT_SECS;
    }

    if (receiver->sender == NULL)
    {
        CIOT_LOGE(TAG, "Sender is null");
        self->status.state = CIOT_STATE_STARTED;
        return CIOT_ERR_NULL_ARG;
    }

    ciot_event_t *event = &receiver->event;
    ciot_iface_t *sender = receiver->sender;

    if (sender->req_status.state != CIOT_IFACE_REQ_STATE_IDLE && (event->which_data == CIOT_EVENT_MSG_TAG))
    {
        CIOT_LOGI(TAG, "Processing event from %s", ciot_iface_to_str(sender));
        bool iface_is_equal = ciot_iface_is_equal(
            sender->req_status.state == CIOT_IFACE_REQ_STATE_SENDED 
            ? &sender->req_status.iface 
            : &sender->info, 
            &event->msg.iface
        );
        if (receiver->proxy != NULL) {
            iface_is_equal = ciot_iface_is_equal(&sender->info, &receiver->proxy->info);
            if(iface_is_equal)
            {
                receiver->proxy = NULL;
            }
        }
        if ((ciot_iface_event_is_ack(event->type) || event->type == CIOT_EVENT_TYPE_MSG) &&
            iface_is_equal)
        {
            // if (sender->req_status.id == event->msg.id)
            // {
            //     CIOT_LOGI(TAG, "Request done");
            //     event->type = CIOT_EVENT_TYPE_DONE;
            // }
            // else
            // {
                CIOT_LOGI(TAG, "Response sended");
                ciot_event_type_t prev_type = event->type;
                event->msg.id = sender->req_status.id;
                event->type = CIOT_EVENT_TYPE_DONE;
                ciot_iface_t *response_iface = self->ifaces.list[sender->req_status.iface.id];
                sender->req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
                ciot_iface_send_rsp(response_iface, &event->msg);
                event->type = prev_type;
            // }
        }
        CIOT_LOGI(TAG, "Event processed");
    }

    if (event->type == CIOT_EVENT_TYPE_MSG)
    {
        if(event->msg.error == CIOT_ERR_OK)
        {
            if(event->msg.type == CIOT_MSG_TYPE_REQUEST)
            {
                if(event->msg.has_proxy == true && ciot_iface_is_equal(&self->iface.info, &event->msg.proxy.iface) && ciot_iface_is_equal(&self->ifaces.list[event->msg.iface.id]->info, &event->msg.iface) && event->msg.proxy.save) {
                    char filename[16];
                    sprintf(filename, CIOT_CONFIG_IFACE_CFG_FILENAME_MASK, (int)event->msg.iface.id);
                    event->msg.error = ciot_storage_save_data(self->storage, filename, &event->msg.data);
                    event->msg.proxy.state = CIOT_PROXY_STATE_PROXY_STATE_SENT;
                    ciot_iface_send_rsp(sender, &event->msg);
                    CIOT_LOGI(TAG, "%s config saved", ciot_iface_to_str(self->ifaces.list[event->msg.iface.id]));
                }
                else if(event->msg.has_proxy == true && event->msg.proxy.state == CIOT_PROXY_STATE_PENDING)
                {
                    // Proxy request handling
                    CIOT_LOGI(TAG, "Processing proxy request from %s", ciot_iface_to_str(sender));
                    uint8_t proxy_id = event->msg.proxy.iface.id;
                    if (proxy_id < self->ifaces.count)
                    {
                        self->receiver.proxy = self->ifaces.list[proxy_id];
                        if (self->receiver.proxy != NULL && self->receiver.proxy->info.type == event->msg.proxy.iface.type)
                        {
                            CIOT_LOGI(TAG, "Forwarding message to proxy iface %s", ciot_iface_to_str(self->receiver.proxy));
                            event->msg.proxy.state = CIOT_PROXY_STATE_READY_TO_PROCESS;
                            ciot_err_t err = ciot_iface_send_msg(self->receiver.proxy, &event->msg);
                            ciot_iface_register_req(self->receiver.proxy, &sender->info, &event->msg, CIOT_IFACE_REQ_STATE_SENDED);
                            event->msg.proxy.state = CIOT_PROXY_STATE_SENT; // sent messages will be not processed locally
                            if(err != CIOT_ERR_OK)
                            {
                                self->receiver.proxy->req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
                            }
                        }
                        else
                        {
                            CIOT_LOGE(TAG, "Error. Invalid proxy %d.", proxy_id);
                            event->type = CIOT_EVENT_TYPE_ERROR;
                            ciot_iface_send_error(sender, CIOT_IFACE_TYPE_UNDEFINED, proxy_id, &event->msg, CIOT_ERR_NULL_ARG);
                        }
                    }
                }
                else
                {
                    // Direct request handling
                    CIOT_LOGI(TAG, "Processing request from %s", ciot_iface_to_str(sender));
                    // CIOT_LOG_MSG_P(TAG, CIOT_LOGV, "RX REQ <- ", sender, event->msg);
                    uint8_t id = event->msg.iface.id;
                    if (id < self->ifaces.count /*&& event->msg->type <= CIOT__MSG_TYPE__MSG_TYPE_REQUEST*/)
                    {
                        ciot_iface_t *iface = self->ifaces.list[id];
                        if (iface != NULL)
                        {
                            CIOT_LOGI(TAG, "Processing message");
                            ciot_iface_process_msg(iface, &event->msg, sender);
                            if (iface->req_status.state == CIOT_IFACE_REQ_STATE_IDLE)
                            {
                                event->type = CIOT_EVENT_TYPE_DONE;
                            }
                        }
                        else if(event->msg.iface.type == CIOT_IFACE_TYPE_CUSTOM)
                        {
                            CIOT_LOGE(TAG, "Error. %d iface is null.", id);
                            event->type = CIOT_EVENT_TYPE_ERROR;
                            ciot_iface_send_error(sender, CIOT_IFACE_TYPE_UNDEFINED, id, &event->msg, CIOT_ERR_NULL_ARG);
                        }
            
                    }
                }
            }
        }
        else
        {
            CIOT_LOGE(TAG, "Error in request message: %s", ciot_err_to_message(event->msg.error));
        }
    }

    receiver->sender = NULL;
    
    self->status.state = self->status.state != CIOT_STATE_PENDING_EVENT
    ? CIOT_STATE_STARTED
    : CIOT_STATE_PENDING_EVENT;
    
    if(self->iface.event_handler != NULL && (event->msg.has_proxy == false || event->msg.proxy.state == CIOT_PROXY_STATE_READY_TO_PROCESS))
    {
        self->iface.event_handler(sender, event, self->iface.event_args);
    }
    
    event->msg.has_proxy = false;
    CIOT_LOGI(TAG, "ciot done");

    return CIOT_ERR_OK;
}

static ciot_err_t ciot_set_iface_list(ciot_t self, ciot_iface_t *ifaces[], int count)
{
    ciot_err_t ret = CIOT_ERR_OK;

    self->ifaces.list = ifaces;
    self->ifaces.count = count;
    const size_t capacity = sizeof(self->status.ifaces) / sizeof(self->status.ifaces[0]);
    self->status.ifaces_count = (size_t)count < capacity ? (size_t)count : capacity;

    for (int i = 0; i < count; i++)
    {
        ciot_iface_t *iface = self->ifaces.list[i];
        if (i < (int)capacity)
        {
            self->status.ifaces[i].type = iface ? iface->info.type : CIOT_IFACE_TYPE_UNDEFINED;
        }
        if (iface != NULL)
        {
            iface->info.id = i;
            CIOT_LOGI(TAG, "Interface %d %s at %p", i, ciot_iface_to_str(iface), iface);
            if(iface->info.id != self->iface.info.id)
            {
                ciot_err_t err = ciot_iface_set_event_handler(iface, ciot_iface_event_handler, self);
                if (err != CIOT_ERR_OK)
                {
                    CIOT_LOGE(TAG, "Interface id:%d type%d register event error: %d", i, iface->info.type, err);
                    ret = err;
                }
            }
        }
        else
        {
            CIOT_LOGI(TAG, "Interface %d is null.", i);
        }
    }

    return ret;
}

static ciot_err_t ciot_iface_event_handler(ciot_iface_t *sender, ciot_event_t *event, void *event_args)
{
    ciot_t self = (ciot_t)event_args;
    ciot_receiver_t *receiver = &self->receiver;

    CIOT_LOGD(TAG, "evt: %s(%lu): %s", ciot_iface_to_str(sender), (long unsigned int)sender->info.id, ciot_event_to_str(event));

    ciot_iface_state_t event_state = CIOT_IFACE_STATE_STOPPED;
    bool changes_state = event->type == CIOT_EVENT_TYPE_STARTED ||
                        event->type == CIOT_EVENT_TYPE_STOPPED ||
                        event->type == CIOT_EVENT_TYPE_ERROR;
    if(event->type == CIOT_EVENT_TYPE_STARTED)
    {
        event_state = CIOT_IFACE_STATE_STARTED;
    }
    if(changes_state)
    {
        sender->state = event_state;
        const size_t capacity = sizeof(self->status.ifaces) / sizeof(self->status.ifaces[0]);
        if(sender->info.id < capacity)
        {
            self->status.ifaces[sender->info.id].state = sender->state;
        }
    }

    // These events are only for the application. Without a handler they end here: in the receiver they
    // would replace the event that answers a pending request (e.g. MQTT SUBSCRIBED right after STARTED).
    if (event->type == CIOT_EVENT_TYPE_DATA ||
        event->type == CIOT_EVENT_TYPE_INTERNAL ||
        (event->type == CIOT_EVENT_TYPE_CUSTOM && !event->msg.has_proxy))
    {
        return self->iface.event_handler != NULL
            ? self->iface.event_handler(sender, event, self->iface.event_args)
            : CIOT_ERR_OK;
    }

#if CIOT_CONFIG_DIRECT_MSG == 1
    // A raw MSG is decoded apart from receiver.event first: if it does not need the receiver it goes
    // to the application now, busy or not, and never touches receiver.event. CIOT_ERR_BUSY means it
    // needs the receiver (or the direct buffer is in use), so it follows the receiver path below.
    if (event->type == CIOT_EVENT_TYPE_MSG && event->which_data == CIOT_EVENT_RAW_TAG &&
        (self->status.state == CIOT_STATE_STARTED ||
         self->status.state == CIOT_STATE_BUSY ||
         self->status.state == CIOT_STATE_PENDING_EVENT))
    {
        ciot_err_t err = ciot_process_direct_msg(self, sender, event);
        if (err != CIOT_ERR_BUSY)
        {
            return err;
        }
    }
#endif

#if CIOT_CONFIG_EVENT_SLOT == 1
    // An ack of an iface with no request pending on it has nothing to answer: it only goes to the
    // application. It waits in the event slot for ciot_task instead of taking the receiver, so the
    // core does not go busy for it and it is not dropped while the core is busy. While the slot is
    // in use it follows the receiver path below.
    if (ciot_iface_event_is_ack(event->type) &&
        sender->req_status.state == CIOT_IFACE_REQ_STATE_IDLE &&
        (self->status.state == CIOT_STATE_STARTED ||
         self->status.state == CIOT_STATE_BUSY ||
         self->status.state == CIOT_STATE_PENDING_EVENT))
    {
        if (ciot_event_slot_put(self, sender, event) == CIOT_ERR_OK)
        {
            return CIOT_ERR_OK;
        }
    }
#endif

    // PENDING_EVENT holds the event that answers the current request until the next
    // ciot_busy_task(); an event from another iface must not overwrite it either
    if (self->status.state == CIOT_STATE_BUSY || self->status.state == CIOT_STATE_PENDING_EVENT)
    {
        // Raw events (e.g. MSG) do not carry a decoded msg, so event->msg.iface is not valid for them
        if(event->which_data == CIOT_EVENT_MSG_TAG && ciot_iface_is_equal(&event->msg.iface, &receiver->event.msg.iface))
        {
            CIOT_LOGI(TAG, "ciot busy but event from same iface. processing...");
            self->status.state = CIOT_STATE_PENDING_EVENT;
        }
        else
        {
            CIOT_LOGE(TAG, "ciot busy. %s(%lu) evt:%s ignored", ciot_iface_to_str(sender), (long unsigned int)sender->info.id, ciot_event_to_str(event));
            return ciot_reject_busy(self, sender, event);
        }
    }

    if (event->type == CIOT_EVENT_TYPE_MSG && self->status.state != CIOT_STATE_STARTED)
    {
        CIOT_LOGE(TAG, "ciot core is not started. %s(%lu) evt:%s ignored", ciot_iface_to_str(sender), (long unsigned int)sender->info.id, ciot_event_to_str(event));
        return ciot_reject_busy(self, sender, event);
    }

    // While starting, receiver.event belongs to the iface being started: the starter waits there
    // for its ack. An iface that already started can still send events on its own (e.g. the nRF
    // USB during the enumeration with the host); written here, they replaced the ack, and the
    // start waited CIOT_CONFIG_START_TIMEOUT_SECS for it. The starter never delivered them anyway.
    if (self->status.state == CIOT_STATE_STARTING && sender->info.id != self->starter.iface_id)
    {
        CIOT_LOGD(TAG, "Starting: %s(%lu) evt:%s ignored", ciot_iface_to_str(sender), (long unsigned int)sender->info.id, ciot_event_to_str(event));
        return CIOT_ERR_OK;
    }

    receiver->event = *event;
    receiver->sender = sender;

    if (event->type == CIOT_EVENT_TYPE_MSG)
    {
        CIOT_ERR_RETURN(ciot_bytes_received(sender, event->raw.bytes, event->raw.size, &receiver->event));
        ciot_log_received_msg(&receiver->event.msg);

        // Only a CUSTOM msg is dispatched from receiver.event, as before. With CIOT_CONFIG_DIRECT_MSG,
        // other device data reaches this point only when the direct buffer was in use; it takes the
        // receiver, so the next sender cannot overwrite receiver.event while the application reads it.
        if(ciot_msg_is_custom(&receiver->event.msg))
        {
            ciot_dispatch_msg(self, sender, &receiver->event);
        }
        else
        {
            self->status.state = CIOT_STATE_BUSY;
            receiver->timeout_timer = ciot_timer_now() + CIOT_CONFIG_BUSY_TIMEOUT_SECS;
        }
    }
    else if(self->status.state == CIOT_STATE_STARTED)
    {
        CIOT_LOGI(TAG, "Event received from %s", ciot_iface_to_str(sender));
        receiver->sender = sender;
        self->status.state = CIOT_STATE_BUSY;
        receiver->timeout_timer = ciot_timer_now() + CIOT_CONFIG_BUSY_TIMEOUT_SECS;
    }

    return CIOT_ERR_OK;
}

static ciot_err_t ciot_reject_busy(ciot_t self, ciot_iface_t *sender, ciot_event_t *event)
{
    if(self->busy_handler != NULL)
    {
        self->busy_handler(sender, event, self->busy_args);
    }
    return CIOT_ERR_BUSY;
}

// A message that fails to decode (e.g. a frame corrupted on the way) is dropped: a partly decoded
// message must not reach the application or take the receiver.
static ciot_err_t ciot_bytes_received(ciot_iface_t *sender, uint8_t *bytes, int size, ciot_event_t *dst)
{
    int decoded;
    if(sender->serializer != NULL)
    {
        decoded = sender->serializer->from_bytes(bytes, size, &dst->msg);
    }
    else
    {
        decoded = ciot_serializer_from_bytes(bytes, size, &dst->msg, CIOT_MSG_FIELDS);
    }
    if(decoded <= 0)
    {
        CIOT_LOGE(TAG, "%s(%lu) msg dropped: decode failed", ciot_iface_to_str(sender), (long unsigned int)sender->info.id);
        return CIOT_ERR_DESERIALIZATION;
    }
    dst->which_data = CIOT_EVENT_MSG_TAG;
    return CIOT_ERR_OK;
}

static void ciot_log_received_msg(ciot_msg_t *msg)
{
#if CIOT_CONFIG_FEATURE_LOG == 1
    if(msg->data.which_type == CIOT_MSG_DATA_LOG_TAG)
    {
        ciot_log_data_t *log = &msg->data.log;
        if(log->level == CIOT_LOG_LEVEL_INFO) CIOT_LOGI(TAG, "[%s] %s", log->tag, log->message);
        if(log->level == CIOT_LOG_LEVEL_WARNING) CIOT_LOGW(TAG, "[%s] %s", log->tag, log->message);
        if(log->level == CIOT_LOG_LEVEL_ERROR) CIOT_LOGE(TAG, "[%s] %s", log->tag, log->message);
    }
#endif
}

// A CUSTOM msg without proxy goes straight to the application handler, in the sender's context.
static bool ciot_msg_is_custom(ciot_msg_t *msg)
{
    return !msg->has_proxy && msg->iface.type == CIOT_IFACE_TYPE_CUSTOM;
}

#if CIOT_CONFIG_DIRECT_MSG == 1
// Whether a received message must go through the receiver (busy state and ciot_busy_task), or can
// go straight to the application handler. ciot_busy_task only acts on proxied messages, on requests
// for a core iface and on answers to a request pending on the sender. For anything else (e.g. data
// a device sends on its own, like advs and acks from a BLE coprocessor) taking the receiver just
// makes the core busy and drops what arrives meanwhile.
static bool ciot_msg_needs_receiver(ciot_iface_t *sender, ciot_msg_t *msg)
{
    if(msg->has_proxy)
    {
        return true;
    }
    if(ciot_msg_is_custom(msg))
    {
        return false;
    }
    return msg->type == CIOT_MSG_TYPE_REQUEST ||
           sender->req_status.state != CIOT_IFACE_REQ_STATE_IDLE;
}

// Decodes a raw message apart from receiver.event and, if it does not need the receiver, hands it
// to the application handler. Returns CIOT_ERR_OK when handled, CIOT_ERR_DESERIALIZATION when it
// was dropped, and CIOT_ERR_BUSY when it must follow the receiver path (it needs the receiver, or
// the direct buffer is in use by another sender).
static ciot_err_t ciot_process_direct_msg(ciot_t self, ciot_iface_t *sender, ciot_event_t *event)
{
    if(!ciot_flag_lock(&self->direct.in_use))
    {
        return CIOT_ERR_BUSY;
    }

    ciot_event_t *direct = &self->direct.event;
    direct->type = event->type;
    ciot_err_t err = ciot_bytes_received(sender, event->raw.bytes, event->raw.size, direct);

    if(err == CIOT_ERR_OK)
    {
        if(ciot_msg_needs_receiver(sender, &direct->msg))
        {
            err = CIOT_ERR_BUSY;
        }
        else
        {
            ciot_log_received_msg(&direct->msg);
            ciot_dispatch_msg(self, sender, direct);
        }
    }

    ciot_flag_unlock(&self->direct.in_use);
    return err;
}
#endif // CIOT_CONFIG_DIRECT_MSG

#if CIOT_CONFIG_DIRECT_MSG == 1 || CIOT_CONFIG_EVENT_SLOT == 1
// Test-and-set of a flag shared with the senders. nRF, ESP32 and ESP8266 use a critical section
// (senders run in interrupts or in other tasks); elsewhere an atomic builtin when the compiler has one.
static bool ciot_flag_lock(volatile bool *flag)
{
#if defined(CIOT_CORE_CRITICAL_ENTER)
    bool locked = false;
    CIOT_CORE_CRITICAL_ENTER();
    if(!*flag)
    {
        *flag = true;
        locked = true;
    }
    CIOT_CORE_CRITICAL_EXIT();
    return locked;
#elif defined(__GNUC__) || defined(__clang__)
    return !__atomic_test_and_set((void *)flag, __ATOMIC_ACQUIRE);
#else
    if(*flag)
    {
        return false;
    }
    *flag = true;
    return true;
#endif
}

static void ciot_flag_unlock(volatile bool *flag)
{
#if defined(CIOT_CORE_CRITICAL_ENTER)
    CIOT_CORE_CRITICAL_ENTER();
    *flag = false;
    CIOT_CORE_CRITICAL_EXIT();
#elif defined(__GNUC__) || defined(__clang__)
    __atomic_clear((void *)flag, __ATOMIC_RELEASE);
#else
    *flag = false;
#endif
}
#endif

#if CIOT_CONFIG_EVENT_SLOT == 1
// Reads a flag set by another context, with the same ordering as ciot_flag_lock: what was written
// before the flag was set is visible once it reads true.
static bool ciot_flag_get(volatile bool *flag)
{
#if defined(CIOT_CORE_CRITICAL_ENTER)
    CIOT_CORE_CRITICAL_ENTER();
    bool value = *flag;
    CIOT_CORE_CRITICAL_EXIT();
    return value;
#elif defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(flag, __ATOMIC_ACQUIRE);
#else
    return *flag;
#endif
}

// Sets a flag read by another context with ciot_flag_get, with release ordering: what was written
// before it is visible once the flag reads true. ciot_flag_lock only has acquire ordering.
static void ciot_flag_set(volatile bool *flag)
{
#if defined(CIOT_CORE_CRITICAL_ENTER)
    CIOT_CORE_CRITICAL_ENTER();
    *flag = true;
    CIOT_CORE_CRITICAL_EXIT();
#elif defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(flag, true, __ATOMIC_RELEASE);
#else
    *flag = true;
#endif
}

// Called by the sender, in its own context (the ESP32 HTTP client reports from its worker task).
// Returns CIOT_ERR_BUSY when the slot still holds an event that ciot_task has not delivered.
static ciot_err_t ciot_event_slot_put(ciot_t self, ciot_iface_t *sender, ciot_event_t *event)
{
    ciot_event_slot_t *slot = &self->event_slot;
    if(!ciot_flag_lock(&slot->in_use))
    {
        return CIOT_ERR_BUSY;
    }
    slot->event = *event;
    slot->sender = sender;
    // Published after the copy: ciot_event_slot_task only reads an event that is complete.
    ciot_flag_set(&slot->ready);
    return CIOT_ERR_OK;
}

// Hands the event in the slot to the application, from ciot_task, as ciot_busy_task would have.
static void ciot_event_slot_task(ciot_t self)
{
    ciot_event_slot_t *slot = &self->event_slot;
    if(!ciot_flag_get(&slot->ready))
    {
        return;
    }
    ciot_event_t *event = &slot->event;
    if(self->iface.event_handler != NULL &&
       (event->msg.has_proxy == false || event->msg.proxy.state == CIOT_PROXY_STATE_READY_TO_PROCESS))
    {
        self->iface.event_handler(slot->sender, event, self->iface.event_args);
    }
    slot->sender = NULL;
    ciot_flag_unlock(&slot->ready);
    ciot_flag_unlock(&slot->in_use);
}
#endif

// Error reply to a CUSTOM msg. Sent with ciot_iface_send_msg instead of ciot_iface_send_error,
// which clears the sender's pending request: the CUSTOM msg is not the answer to that request, and
// clearing it would keep ciot_busy_task from forwarding the answer when it arrives.
static void ciot_send_custom_error(ciot_iface_t *sender, ciot_iface_type_t iface_type, uint16_t iface_id, ciot_msg_t *msg, ciot_err_t err)
{
    msg->iface.type = iface_type;
    msg->iface.id = iface_id;
    msg->error = err;
    msg->type = CIOT_MSG_TYPE_RESPONSE;
    ciot_iface_send_msg(sender, msg);
}

// Hands a decoded message that does not need the receiver to the application handler. As before,
// only a CUSTOM message gets an error back when there is no handler or the handler fails; for the
// others ciot_busy_task ignored the handler result.
static void ciot_dispatch_msg(ciot_t self, ciot_iface_t *sender, ciot_event_t *event)
{
    bool custom = event->msg.iface.type == CIOT_IFACE_TYPE_CUSTOM;

    if(self->iface.event_handler == NULL)
    {
        if(custom)
        {
            CIOT_LOGE(TAG, "ciot event handler is null");
            ciot_send_custom_error(sender, CIOT_IFACE_TYPE_CIOT, self->iface.info.id, &event->msg, CIOT_ERR_NULL_EVENT_HANDLER);
        }
        return;
    }

    ciot_err_t err = self->iface.event_handler(sender, event, self->iface.event_args);
    if(err != CIOT_ERR_OK && custom)
    {
        CIOT_LOGE(TAG, "error from application event handler: %s", ciot_err_to_message(err));
        ciot_send_custom_error(sender, event->msg.iface.type, event->msg.iface.id, &event->msg, err);
    }
}

ciot_err_t ciot_set_busy_handler(ciot_t self, ciot_iface_event_handler_fn busy_handler, void *busy_args)
{
    CIOT_ERR_NULL_CHECK(self);
    self->busy_handler = busy_handler;
    self->busy_args = busy_args;
    return CIOT_ERR_OK;
}

ciot_iface_state_t ciot_iface_get_state(ciot_t self, uint16_t iface_id)
{
    const size_t capacity = self == NULL
        ? 0
        : sizeof(self->status.ifaces) / sizeof(self->status.ifaces[0]);
    if(self == NULL || iface_id >= self->ifaces.count)
    {
        return CIOT_IFACE_STATE_STOPPED;
    }
    if(iface_id < capacity)
    {
        return self->status.ifaces[iface_id].state;
    }
    return self->ifaces.list[iface_id] != NULL
        ? self->ifaces.list[iface_id]->state
        : CIOT_IFACE_STATE_STOPPED;
}