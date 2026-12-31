/**
 * @file ciot.h
 * @author your name (you@domain.com)
 * @brief 
 * @version 0.1
 * @date 2024-11-27
 * 
 * @copyright Copyright (c) 2024
 * 
 */

#ifndef __CIOT__H__
#define __CIOT__H__

#include "ciot_iface.h"
#include "ciot_storage.h"
#include "ciot_types.h"

#if defined(ICACHE_FLASH) || defined(ICACHE_RAM_ATTR) || defined(CONFIG_IDF_TARGET_ESP8266)
#define CIOT_TARGET_ESP8266
#elif defined(_WIN32)
#define CIOT_TARGET_WIN
#elif defined(ARDUINO)
#define CIOT_TARGET_INO
#elif defined(ESP_PLATFORM)
#define CIOT_TARGET_ESP32
#elif defined(NRF51) || defined(NRF52) || defined(NRF52840_XXAA)
#define CIOT_TARGET_NRF
#elif defined(__LINUX__) || defined(__gnu_linux__) || defined(__linux__)
#define CIOT_TARGET_LINUX
#else
#define CIOT_TARGET_UNKNOWN
#warning "Target undefined."
#endif

#define CIOT_VER 0,30,0,8

#ifndef CIOT_CONFIG_IFACE_CFG_FILENAME_MASK
#define CIOT_CONFIG_IFACE_CFG_FILENAME_MASK "cfg%d.dat"
#endif

// 1: a received message that does not need the core (data a device sends on its own) is decoded
// apart from the receiver and handed to the application handler right away, in the sender's
// context (another task or an interrupt), even while the core is busy. The application handler
// must then be safe to call from those contexts at the same time as from ciot_task.
// 0 (default): it takes the receiver and reaches the application from ciot_task, and is dropped
// while the core is busy. CUSTOM messages go to the application in the sender's context either way.
#ifndef CIOT_CONFIG_DIRECT_MSG
#define CIOT_CONFIG_DIRECT_MSG 0
#endif

// 1: an ack event (STARTED, STOPPED, DONE, ERROR) of an iface with no request pending on it waits
// in its own slot and reaches the application from the next ciot_task. ciot_busy_task has nothing
// to answer with it, so it does not take the receiver: the core does not go busy for it (a
// request arriving meanwhile, e.g. from the HTTP server, was dropped) and it is not dropped while
// the core is busy. One event at a time: while the slot is in use, the next one takes the receiver,
// as with 0. Costs one ciot_event_t of RAM.
// 0: the event takes the receiver, makes the core busy until the next ciot_task and is dropped
// while the core is busy. Default on nRF, where RAM is short.
#ifndef CIOT_CONFIG_EVENT_SLOT
#if defined(CIOT_PLATFORM_NRF)
#define CIOT_CONFIG_EVENT_SLOT 0
#else
#define CIOT_CONFIG_EVENT_SLOT 1
#endif
#endif

#if defined(CIOT_TARGET_WIN) || defined(CIOT_TARGET_LINUX)
#include "mongoose.h"
extern struct mg_mgr mg;
#define CIOT_HANDLE &mg
#define CIOT_MG_ENABLED
#ifndef CIOT_CONFIG_MG_POOL_INTERVAL_MS
#define CIOT_CONFIG_MG_POOL_INTERVAL_MS 10
#endif
#else
#define CIOT_HANDLE NULL
#endif

typedef struct ciot *ciot_t;

typedef struct ciot_ifaces
{
    ciot_iface_t **list;
    ciot_msg_data_t **cfgs;
    uint8_t count;
} ciot_ifaces_t;

typedef struct ciot_cfg
{
    ciot_ifaces_t ifaces;
    ciot_storage_t storage;
} ciot_cfg_t;

typedef struct ciot_starter
{
    uint32_t iface_id;
    bool waiting_result;
    uint64_t timer;
} ciot_starter_t;

typedef struct ciot_receiver
{
    bool serialized;
    ciot_iface_t *sender;
    ciot_iface_t *proxy;
    ciot_event_t event;
    uint64_t timeout_timer;
} ciot_receiver_t;

#if CIOT_CONFIG_DIRECT_MSG == 1
// Holds a message decoded apart from receiver.event, so data that does not need the receiver
// reaches the application without touching it. One sender at a time.
typedef struct ciot_direct
{
    ciot_event_t event;
    volatile bool in_use;
} ciot_direct_t;
#endif

#if CIOT_CONFIG_EVENT_SLOT == 1
// An ack event waiting for ciot_task to hand it to the application (see CIOT_CONFIG_EVENT_SLOT).
// in_use is taken by the sender before the copy; ready is set once the copy is complete.
typedef struct ciot_event_slot
{
    ciot_event_t event;
    ciot_iface_t *sender;
    volatile bool in_use;
    volatile bool ready;
} ciot_event_slot_t;
#endif

struct ciot
{
    ciot_iface_t iface;
    ciot_cfg_t cfg;
    ciot_status_t status;
    ciot_info_t info;
    ciot_ifaces_t ifaces;
    ciot_starter_t starter;
    ciot_receiver_t receiver;
#if CIOT_CONFIG_DIRECT_MSG == 1
    ciot_direct_t direct;
#endif
#if CIOT_CONFIG_EVENT_SLOT == 1
    ciot_event_slot_t event_slot;
#endif
    ciot_err_t error;
    ciot_storage_t storage;
    ciot_iface_event_handler_fn *busy_handler;
    void *busy_args;
};

ciot_t ciot_new(void);
ciot_err_t ciot_init(ciot_t self);
ciot_err_t ciot_start(ciot_t self, ciot_cfg_t *cfg);
ciot_err_t ciot_stop(ciot_t self);
ciot_err_t ciot_task(ciot_t self);
ciot_err_t ciot_process_req(ciot_t self, ciot_req_t *req);
ciot_err_t ciot_get_cfg(ciot_t self, ciot_cfg_t *cfg);
ciot_err_t ciot_get_status(ciot_t self, ciot_status_t *status);
ciot_err_t ciot_get_info(ciot_t self, ciot_info_t *info);
ciot_err_t ciot_delete_cfg(ciot_t self, ciot_iface_info_t *iface);
ciot_err_t ciot_save_cfg(ciot_t self, ciot_iface_info_t *iface);
ciot_err_t ciot_load_cfg(ciot_t self, ciot_iface_info_t *iface, ciot_msg_data_t *cfg);
ciot_err_t ciot_get_ifaces_info(ciot_t self, ciot_info_t *info);
ciot_err_t ciot_delete_all(ciot_t self);
bool ciot_cfg_exists(ciot_t self, uint8_t iface_id);
const char *ciot_event_to_str(ciot_event_t *event);
ciot_iface_state_t ciot_iface_get_state(ciot_t self, uint16_t iface_id);
/**
 * @brief Register a handler called when ciot core rejects an event because it is busy.
 *
 * The event is forwarded exactly as received from the sender iface (MSG events are still raw),
 * so the application can decode it and notify the requester. The handler runs in the sender's
 * context, which may be a different task than the one running ciot_task.
 */
ciot_err_t ciot_set_busy_handler(ciot_t self, ciot_iface_event_handler_fn busy_handler, void *busy_args);

#endif  //!__CIOT__H__