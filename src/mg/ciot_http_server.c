/**
 * @file ciot_http_server.c
 * @author your name (you@domain.com)
 * @brief
 * @version 0.1
 * @date 2024-12-11
 *
 * @copyright Copyright (c) 2024
 *
 */

#include "ciot_config.h"

#if CIOT_CONFIG_FEATURE_HTTP_SERVER == 1 && defined(CIOT_PLATFORM_MONGOOSE)

#include "ciot_http_server.h"
#include "mongoose.h"

#if MG_ENABLE_SOCKET && !defined(closesocket)
#include <unistd.h>
#define closesocket(x) close(x)
#endif

struct ciot_http_server
{
    ciot_http_server_base_t base;
    struct mg_mgr *mgr;
    struct mg_connection *conn_rx;
    struct mg_connection *conn_tx;
    char endpoint[64];
};

static const char *TAG = "ciot_http_server";

static bool check_method(struct mg_http_message *hm, const char *method);
static void ciot_http_server_event_handler(struct mg_connection *c, int ev, void *ev_data);
static void ciot_http_server_close_conn(struct mg_connection *c);

ciot_http_server_t ciot_http_server_new(void *handle)
{
    ciot_http_server_t self = calloc(1, sizeof(struct ciot_http_server));
    ciot_http_server_init(self);
    self->mgr = handle;
    return self;
}

ciot_err_t ciot_http_server_start(ciot_http_server_t self, ciot_http_server_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(cfg);
    CIOT_ERR_NULL_CHECK(self->mgr);

    ciot_http_server_base_t *base = &self->base;

    char endpoint[sizeof(self->endpoint)];
    snprintf(endpoint, sizeof(endpoint), "%s:%ld", cfg->address, (long int)cfg->port);

    if (self->conn_rx != NULL && !self->conn_rx->is_closing && strcmp(endpoint, self->endpoint) == 0)
    {
        // Already listening on this endpoint; binding it again would fail.
        base->cfg = *cfg;
        base->iface.req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
        return CIOT_ERR_OK;
    }

    if (self->conn_rx != NULL)
    {
        ciot_http_server_close_conn(self->conn_rx);
        self->conn_rx = NULL;
    }

    strcpy(self->endpoint, endpoint);

    base->cfg = *cfg;

    self->conn_rx = mg_http_listen(self->mgr, self->endpoint, ciot_http_server_event_handler, self);
    if (self->conn_rx == NULL)
    {
        base->status.state = CIOT_HTTP_SERVER_STATE_ERROR;
        return CIOT_ERR_FAIL;
    }
    else
    {

        return CIOT_ERR_OK;
    }
}

ciot_err_t ciot_http_server_stop(ciot_http_server_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    ciot_http_server_base_t *base = &self->base;
    if (self->conn_rx != NULL)
    {
        ciot_http_server_close_conn(self->conn_rx);
        self->conn_rx = NULL;
    }
    if (base->status.state != CIOT_HTTP_SERVER_STATE_STOPPED)
    {
        base->status.state = CIOT_HTTP_SERVER_STATE_STOPPED;
        ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STOPPED);
    }
    else
    {
        // Nothing changed, so no event will answer the request.
        base->iface.req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
    }
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_server_send_bytes(ciot_http_server_t self, uint8_t *data, int size)
{
    mg_printf(self->conn_tx,
              "HTTP/1.0 200 OK\r\n"
#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
              "Access-Control-Allow-Origin: " CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN "\r\n"
#endif
              "Content-Type: octet-stream\r\n"
              "Content-Length: %d\r\n\r\n",
              size);
    mg_send(self->conn_tx, data, size);
    return CIOT_ERR_OK;
}

// Answers a message the core did not take (busy with another request, or a frame that does not
// decode): no response will come for it, and the client would wait until its own timeout.
// 503 tells the client to retry.
static void ciot_http_server_send_rejected(struct mg_connection *c, ciot_err_t err)
{
    const char *status = err == CIOT_ERR_BUSY ? "503 Service Unavailable\r\nRetry-After: 1"
                         : err == CIOT_ERR_DESERIALIZATION ? "400 Bad Request"
                         : "500 Internal Server Error";
    CIOT_LOGW(TAG, "Message not taken by the core: %s", ciot_err_to_message(err));
    mg_printf(c,
              "HTTP/1.0 %s\r\n"
#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
              "Access-Control-Allow-Origin: " CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN "\r\n"
#endif
              "Content-Length: 0\r\n\r\n",
              status);
    // The response is complete. Like mg_http_reply, clear is_resp: while it is set, Mongoose parses
    // no further request on this connection and does not honor "Connection: close".
    c->is_resp = 0;
}

static bool check_method(struct mg_http_message *hm, const char *method)
{
    size_t len = strlen(method);
    return hm->method.len == len && strncmp(hm->method.buf, method, len) == 0;
}

static void ciot_http_server_event_handler(struct mg_connection *c, int ev, void *ev_data)
{
    ciot_http_server_t self = c->fn_data;
    if (self == NULL)
    {
        return;
    }
    ciot_http_server_base_t *base = &self->base;
    ciot_event_t event = {0};
    mg_event_t mg_ev = ev;

    switch (mg_ev)
    {
    case MG_EV_ERROR:
    {
        CIOT_LOGE(TAG, "MG_EV_ERROR (%s)", (char *)ev_data);
        base->status.state = CIOT_HTTP_SERVER_STATE_ERROR;
        event.type = CIOT_EVENT_TYPE_ERROR;
        ciot_iface_send_event(&base->iface, &event);
        break;
    }
    case MG_EV_OPEN:
    {
        CIOT_LOGI(TAG, "MG_EV_OPEN url:%s:%d", base->cfg.address, base->cfg.port);
        if (base->status.state != CIOT_HTTP_SERVER_STATE_STARTED)
        {
            base->status.state = CIOT_HTTP_SERVER_STATE_STARTED;
            event.type = CIOT_EVENT_TYPE_STARTED;
            ciot_iface_send_event(&base->iface, &event);
        }
        break;
    }
    case MG_EV_CLOSE:
    {
        CIOT_LOGI(TAG, "MG_EV_CLOSE");
        if (c == self->conn_rx)
        {
            self->conn_rx = NULL;
            base->status.state = CIOT_HTTP_SERVER_STATE_STOPPED;
            event.type = CIOT_EVENT_TYPE_STOPPED;
            ciot_iface_send_event(&base->iface, &event);
        }
        if (c == self->conn_tx)
        {
            self->conn_tx = NULL;
        }
        break;
    }
    case MG_EV_HTTP_MSG:
    {
        CIOT_LOGI(TAG, "MG_EV_HTTP_MSG");
        struct mg_http_message *hm = (struct mg_http_message *)ev_data;
        mg_http_parse((char *)c->recv.buf, c->recv.len, hm);
        self->conn_tx = c;
        if (mg_match(hm->uri, mg_str(base->cfg.route), NULL) && check_method(hm, "POST"))
        {
            size_t sent = c->send.len;
            ciot_err_t err = ciot_iface_send_event_data(&base->iface, CIOT_EVENT_TYPE_MSG, (uint8_t *)hm->body.buf, hm->body.len);
            // A message answered while it was handled (e.g. the error reply to a CUSTOM msg) already
            // has its response queued on the connection.
            if (err != CIOT_ERR_OK && c->send.len == sent)
            {
                ciot_http_server_send_rejected(c, err);
            }
        }
        else if(self->base.custom_api.enabled && mg_match(hm->uri, mg_str(self->base.custom_api.uri), NULL))
        {
            self->base.custom_api.handler(self, hm->uri.buf, hm->uri.len, hm->method.buf, (uint8_t *)hm->body.buf, hm->body.len, self->base.custom_api.args);
        }
        else if (self->base.upload_api.enabled && mg_match(hm->uri, mg_str(self->base.upload_api.uri), NULL) && check_method(hm, self->base.upload_api.method))
        {
            if (hm->body.len == 0 || hm->body.len > self->base.upload_api.max_size)
            {
                CIOT_LOGW(TAG, "Upload rejected: body.len %d, max %d", (int)hm->body.len, (int)self->base.upload_api.max_size);
                mg_printf(self->conn_tx, "HTTP/1.0 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
            }
            else
            {
                ciot_err_t err = self->base.upload_api.handler(self->base.upload_api.args, (uint8_t *)hm->body.buf, hm->body.len);
                if (err == CIOT_ERR_OK)
                {
                    mg_printf(self->conn_tx, "HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n");
                }
                else
                {
                    const char *msg = ciot_err_to_message(err);
                    mg_printf(self->conn_tx, "HTTP/1.0 400 Bad Request\r\nContent-Length: %d\r\n\r\n%s", (int)strlen(msg), msg);
                }
            }
        }
        else if (mg_match(hm->uri, mg_str("/"), NULL) && check_method(hm, "GET") && base->homepage.size > 0)
        {
            mg_printf(self->conn_tx,
                      "HTTP/1.0 200 OK\r\n"
#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
                      "Access-Control-Allow-Origin: " CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN "\r\n"
#endif
                      "Content-Type: text/html\r\n"
                      "%s"
                      "Content-Length: %d\r\n"
                      "\r\n",
                      base->homepage.gz ? "Content-Encoding: gzip\r\n" : "",
                      (int)base->homepage.size);
            mg_send(self->conn_tx, base->homepage.data, base->homepage.size);
        }
        else if (base->cfg.root[0] != '\0' && check_method(hm, "GET"))
        {
            struct mg_http_serve_opts opts = {0};
            opts.root_dir = base->cfg.root;
            mg_http_serve_dir(c, hm, &opts);
        }
        else
        {
            ciot_http_server_event_data_t evt_data = {0};
            size_t uri_size = hm->uri.len;
            size_t body_size = hm->body.len;
            if (uri_size > sizeof(evt_data.uri)) uri_size = sizeof(evt_data.uri);
            if (body_size > sizeof(evt_data.body)) body_size = sizeof(evt_data.body);
            memcpy(evt_data.uri, hm->uri.buf, uri_size);
            memcpy(evt_data.body, hm->body.buf, body_size);
            ciot_iface_send_event_data(&base->iface, CIOT_EVENT_TYPE_DATA, (uint8_t *)&evt_data, sizeof(evt_data));
        }
        break;
    }
    default:
        return;
    }
}

static void ciot_http_server_close_conn(struct mg_connection *c)
{
    c->fn_data = NULL;
#if MG_ENABLE_SOCKET && !MG_ENABLE_FREERTOS_TCP
    MG_SOCKET_TYPE fd = (MG_SOCKET_TYPE)(size_t)c->fd;
    if (fd != MG_INVALID_SOCKET)
    {
        closesocket(fd);
        c->fd = (void *)(size_t)MG_INVALID_SOCKET;
    }
#endif
    c->is_closing = 1;
}

#endif // CIOT_CONFIG_FEATURE_HTTP_SERVER == 1
