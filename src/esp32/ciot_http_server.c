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

#if CIOT_CONFIG_FEATURE_HTTP_SERVER == 1 && defined(CIOT_PLATFORM_ESP32)

#include "ciot_http_server.h"
#include "esp_http_server.h"
#include "freertos/event_groups.h"

#define CIOT_HTTP_SERVER_RESP_READY_BIT BIT0

#ifndef CIOT_CONFIG_HTTP_SERVER_TIMEOUT_MS
#define CIOT_CONFIG_HTTP_SERVER_TIMEOUT_MS 30000
#endif

#ifndef CIOT_CONFIG_HTTP_SERVER_MAX_RESP_SIZE
#define CIOT_CONFIG_HTTP_SERVER_MAX_RESP_SIZE 512
#endif

struct ciot_http_server
{
    ciot_http_server_base_t base;
    httpd_handle_t handle;
    httpd_req_t *req;
    uint8_t resp[CIOT_CONFIG_HTTP_SERVER_MAX_RESP_SIZE];
    uint16_t resp_size;
    EventGroupHandle_t event_group;
};

static const char *TAG = "ciot_http_server";

static ciot_err_t ciot_https_register_routes(ciot_http_server_t self);
static esp_err_t ciot_http_server_api_handler(httpd_req_t *req);
static esp_err_t ciot_http_server_file_handler(httpd_req_t *req);
static const char *get_mime_type(const char *filename);
static esp_err_t ciot_http_server_custom_api_handler(httpd_req_t *req);
static esp_err_t ciot_http_server_upload_handler(httpd_req_t *req);
static httpd_method_t http_method_from_str(const char *method);

ciot_http_server_t ciot_http_server_new(void *handle)
{
    ciot_http_server_t self = calloc(1, sizeof(struct ciot_http_server));
    self->event_group = xEventGroupCreate();
    ciot_http_server_init(self);
    // Requests are delivered from the httpd task: they must not share the event buffer
    // with the ifaces of other tasks.
    ciot_iface_alloc_event_buf(&self->base.iface);
    return self;
}

ciot_err_t ciot_http_server_start(ciot_http_server_t self, ciot_http_server_cfg_t *cfg)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(cfg);

    ciot_http_server_base_t *base = &self->base;

    if (self->handle == NULL)
    {
        base->cfg = *cfg;
    }

    httpd_config_t httpd_config = HTTPD_DEFAULT_CONFIG();
    httpd_config.server_port = cfg->port;
    httpd_config.max_uri_handlers = 4;
    httpd_config.uri_match_fn = httpd_uri_match_wildcard;
    httpd_config.stack_size = 8192;

    esp_err_t err_code = httpd_start(&self->handle, &httpd_config);
    if (err_code == ESP_OK)
    {
        ESP_LOGI(TAG, "Server Started on port %lu", (unsigned long)cfg->port);
        base->cfg = *cfg;
        ciot_https_register_routes(self);
        base->status.state = CIOT_HTTP_SERVER_STATE_STARTED;
        ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STARTED);
    }
    else if (self->handle == NULL)
    {
        // A server that was already running keeps running, with its configuration and state.
        base->status.state = CIOT_HTTP_SERVER_STATE_ERROR;
    }

    if (err_code != ESP_OK)
    {
        CIOT_LOGE(TAG, "Start error: %s", esp_err_to_name(err_code));
        return CIOT_ERR_FAIL;
    }
    return CIOT_ERR_OK;
}

ciot_err_t ciot_http_server_stop(ciot_http_server_t self)
{
    CIOT_ERR_NULL_CHECK(self);
    ciot_http_server_base_t *base = &self->base;

    if (self->handle != NULL)
    {
        esp_err_t err_code = httpd_stop(self->handle);
        if (err_code != ESP_OK)
        {
            CIOT_LOGE(TAG, "Stop error: %s", esp_err_to_name(err_code));
            return CIOT_ERR_FAIL;
        }
        self->handle = NULL;
    }

    if (base->status.state == CIOT_HTTP_SERVER_STATE_STOPPED)
    {
        // Nothing changed, so no event will answer the request.
        base->iface.req_status.state = CIOT_IFACE_REQ_STATE_IDLE;
        return CIOT_ERR_OK;
    }

    base->status.state = CIOT_HTTP_SERVER_STATE_STOPPED;
    return ciot_iface_send_event_type(&base->iface, CIOT_EVENT_TYPE_STOPPED);
}

ciot_err_t ciot_http_server_send_bytes(ciot_http_server_t self, uint8_t *data, int size)
{
    CIOT_ERR_NULL_CHECK(self);
    CIOT_ERR_NULL_CHECK(data);
    if(size > sizeof(self->resp))
    {
        CIOT_LOGW(TAG, "Response size %d exceeds buffer size %d, truncating", size, (int)sizeof(self->resp));
        size = sizeof(self->resp);
    }
    memcpy(self->resp, data, size);
    self->resp_size = size;
    xEventGroupSetBits(self->event_group, CIOT_HTTP_SERVER_RESP_READY_BIT);
    return CIOT_ERR_OK;
}

static ciot_err_t ciot_https_register_routes(ciot_http_server_t self)
{
    CIOT_LOGI(TAG, "Registering route: %s", self->base.cfg.route);
    httpd_uri_t post_uri = {
        .uri = self->base.cfg.route,
        .handler = ciot_http_server_api_handler,
        .method = HTTP_POST,
        .user_ctx = self,
    };
    esp_err_t err = httpd_register_uri_handler(self->handle, &post_uri);
    if (err)
    {
        CIOT_LOGE(TAG, "Register uri error: %s", esp_err_to_name(err));
        return CIOT_ERR_FAIL;
    }

    if (self->base.custom_api.enabled && self->base.custom_api.handler != NULL)
    {
        CIOT_LOGI(TAG, "Registering route: %s", self->base.custom_api.uri);
        httpd_uri_t post_uri = {
            .uri = self->base.custom_api.uri,
            .handler = ciot_http_server_custom_api_handler,
            .method = HTTP_ANY,
            .user_ctx = self,
        };
        esp_err_t err = httpd_register_uri_handler(self->handle, &post_uri);
        if (err)
        {
            CIOT_LOGE(TAG, "Register uri error: %s", esp_err_to_name(err));
            return CIOT_ERR_FAIL;
        }
    }

    if (self->base.upload_api.enabled && self->base.upload_api.handler != NULL)
    {
        CIOT_LOGI(TAG, "Registering route: %s", self->base.upload_api.uri);
        httpd_uri_t upload_uri = {
            .uri = self->base.upload_api.uri,
            .handler = ciot_http_server_upload_handler,
            .method = http_method_from_str(self->base.upload_api.method),
            .user_ctx = self,
        };
        esp_err_t err = httpd_register_uri_handler(self->handle, &upload_uri);
        if (err)
        {
            CIOT_LOGE(TAG, "Register uri error: %s", esp_err_to_name(err));
            return CIOT_ERR_FAIL;
        }
    }

    CIOT_LOGI(TAG, "Registering route: /*");
    httpd_uri_t file_uri = {
        .uri = "/*",
        .method = HTTP_GET,
        .handler = ciot_http_server_file_handler,
        .user_ctx = self};
    err = httpd_register_uri_handler(self->handle, &file_uri);
    if (err)
    {
        CIOT_LOGE(TAG, "Register uri error: %s", esp_err_to_name(err));
        return CIOT_ERR_FAIL;
    }
    return CIOT_ERR_OK;
}

// Answers a message the core did not take (busy with another request, or a frame that does not
// decode): no response will come for it, so waiting CIOT_CONFIG_HTTP_SERVER_TIMEOUT_MS only blocked
// the server, which serves one request at a time. 503 tells the client to retry.
static void ciot_http_server_send_rejected(httpd_req_t *req, ciot_err_t err)
{
    CIOT_LOGW(TAG, "Message not taken by the core: %s", ciot_err_to_message(err));
    if (err == CIOT_ERR_BUSY)
    {
        httpd_resp_set_status(req, "503 Service Unavailable");
        httpd_resp_set_hdr(req, "Retry-After", "1");
    }
    else if (err == CIOT_ERR_DESERIALIZATION)
    {
        httpd_resp_set_status(req, HTTPD_400);
    }
    else
    {
        httpd_resp_set_status(req, HTTPD_500);
    }
#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN);
#endif
    httpd_resp_send(req, NULL, 0);
}

static esp_err_t ciot_http_server_api_handler(httpd_req_t *req)
{
    ciot_http_server_t self = (ciot_http_server_t)req->user_ctx;
    uint8_t req_data[CIOT_CONFIG_MSG_SIZE] = {0};

    if (self == NULL)
    {
        CIOT_LOGE(TAG, "Null context");
        return ESP_FAIL;
    }

    int recv_size = req->content_len;
    if (recv_size > (int)sizeof(req_data))
    {
        CIOT_LOGW(TAG, "HTTP payload truncated before event send: %d > %d", recv_size, (int)sizeof(req_data));
        recv_size = sizeof(req_data);
    }

    int bytes_read = httpd_req_recv(req, (char *)req_data, recv_size);
    if (bytes_read < 0)
    {
        CIOT_LOGE(TAG, "Failed to read request body: %d", bytes_read);
        return bytes_read;
    }

    ciot_err_t err = ciot_iface_send_event_data(&self->base.iface, CIOT_EVENT_TYPE_MSG, req_data, bytes_read);
    if (err != CIOT_ERR_OK && self->resp_size == 0)
    {
        // A message answered while it was handled (e.g. the error reply to a CUSTOM msg) still
        // goes out below with its own response.
        ciot_http_server_send_rejected(req, err);
        return ESP_OK;
    }

    if (self->resp_size == 0)
    {
        xEventGroupClearBits(self->event_group, CIOT_HTTP_SERVER_RESP_READY_BIT);
        xEventGroupWaitBits(
            self->event_group,
            CIOT_HTTP_SERVER_RESP_READY_BIT,
            pdTRUE,
            pdFALSE,
            pdMS_TO_TICKS(CIOT_CONFIG_HTTP_SERVER_TIMEOUT_MS));
    }

    if (self->resp_size > 0)
    {
        CIOT_LOGI(TAG, "Resp OK");
        httpd_resp_set_status(req, HTTPD_200);
        httpd_resp_set_type(req, HTTPD_TYPE_OCTET);
#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN);
#endif
        httpd_resp_send(req, (const char *)self->resp, self->resp_size);
        self->resp_size = 0;
    }
    else
    {
        CIOT_LOGW(TAG, "Timeout waiting for response");
        httpd_resp_send_408(req);
    }

    return CIOT_ERR_OK;
}

static esp_err_t ciot_http_server_file_handler(httpd_req_t *req)
{
    ciot_http_server_t self = (ciot_http_server_t)req->user_ctx;

#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN);
#endif

    /* req->uri includes the query string (e.g. "/?username=wesley"), unlike
     * the mongoose backend's hm->uri - strip it before any path matching. */
    char uri_path[36];
    const char *query = strchr(req->uri, '?');
    size_t uri_len = query ? (size_t)(query - req->uri) : strlen(req->uri);
    if (uri_len >= sizeof(uri_path))
        uri_len = sizeof(uri_path) - 1;
    memcpy(uri_path, req->uri, uri_len);
    uri_path[uri_len] = '\0';

    if (((strcmp(uri_path, "/") == 0) || (strcmp(uri_path, "/index.html") == 0)) && self->base.homepage.size > 0)
    {
        if (self->base.homepage.gz)
        {
            CIOT_LOGI(TAG, "Serving embed gzip");
            httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
        }
        else
        {
            CIOT_LOGI(TAG, "Serving embed html");
        }
        httpd_resp_send(req, (const char *)self->base.homepage.data, self->base.homepage.size - 1);
        return ESP_OK;
    }

    char filepath[36];
    snprintf(filepath, sizeof(filepath), "/fs%.*s", (int)(sizeof(filepath) - 4), uri_path);

    // Verificar se a URI é "/", servir "index.html"
    if (strcmp(uri_path, "/") == 0)
    {
        CIOT_LOGI(TAG, "Serving fs html");
        strcpy(filepath, "/fs/index.html");
    }

    // Buffer para armazenar o valor do cabeçalho "Accept-Encoding"
    char accept_encoding[16] = {0};
    httpd_req_get_hdr_value_str(req, "Accept-Encoding", accept_encoding, sizeof(accept_encoding));

    // Verificar suporte a gzip
    bool supports_gzip = strstr(accept_encoding, "gzip") != NULL;

    // Modificar o caminho para tentar servir o arquivo gzip, se suportado
    if (supports_gzip)
    {
        char gz_filepath[39];
        snprintf(gz_filepath, sizeof(gz_filepath), "%s.gz", filepath);
        FILE *gz_file = fopen(gz_filepath, "r");
        if (gz_file)
        {
            ESP_LOGI(TAG, "Serving gzip file: %s", gz_filepath);
            httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
            strcpy(filepath, gz_filepath); // Atualizar para o arquivo gzip
            fclose(gz_file);               // Fechar para reabrir na leitura abaixo
        }
    }

    // Abrir o arquivo solicitado
    FILE *file = fopen(filepath, "r");
    if (!file)
    {
        ESP_LOGE(TAG, "Failed to open file: %s", filepath);
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    // Configurar o cabeçalho com o tipo de conteúdo adequado
    httpd_resp_set_type(req, get_mime_type(filepath));

    // Ler o arquivo e enviar seu conteúdo
    char buffer[128];
    size_t read_bytes;
    while ((read_bytes = fread(buffer, 1, sizeof(buffer), file)) > 0)
    {
        if (httpd_resp_send_chunk(req, buffer, read_bytes) != ESP_OK)
        {
            fclose(file);
            return ESP_FAIL;
        }
    }

    // Enviar a resposta final
    httpd_resp_send_chunk(req, NULL, 0);

    fclose(file);
    return ESP_OK;
}

static const char *get_mime_type(const char *filename)
{
    if (strstr(filename, ".html"))
        return "text/html";
    if (strstr(filename, ".css"))
        return "text/css";
    if (strstr(filename, ".js"))
        return "application/javascript";
    if (strstr(filename, ".png"))
        return "image/png";
    if (strstr(filename, ".jpg"))
        return "image/jpeg";
    if (strstr(filename, ".ico"))
        return "image/x-icon";
    if (strstr(filename, ".svg"))
        return "image/svg+xml";
    return "text/plain";
}

static esp_err_t ciot_http_server_custom_api_handler(httpd_req_t *req)
{
    ciot_http_server_t self = (ciot_http_server_t)req->user_ctx;
    uint8_t req_data[CIOT_CONFIG_MSG_SIZE] = {0};
    int recv_size = req->content_len;

    if (self == NULL)
    {
        CIOT_LOGE(TAG, "Null context");
        return ESP_FAIL;
    }

    if (recv_size > (int)sizeof(req_data))
    {
        CIOT_LOGW(TAG, "Custom API payload truncated: %d > %d", recv_size, (int)sizeof(req_data));
        recv_size = sizeof(req_data);
    }

    int bytes_read = httpd_req_recv(req, (char *)req_data, recv_size);
    if (bytes_read < 0)
    {
        CIOT_LOGE(TAG, "Failed to read custom API body: %d", bytes_read);
        return bytes_read;
    }

    switch (req->method)
    {
    case HTTP_DELETE:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "DELETE", req_data, bytes_read, self->base.custom_api.args);
        break;
    case HTTP_GET:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "GET", req_data, bytes_read, self->base.custom_api.args);
        break;
    case HTTP_HEAD:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "HEAD", req_data, bytes_read, self->base.custom_api.args);
        break;
    case HTTP_POST:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "POST", req_data, bytes_read, self->base.custom_api.args);
        break;
    case HTTP_PUT:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "PUT", req_data, bytes_read, self->base.custom_api.args);
        break;
    case HTTP_CONNECT:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "CONNECT", req_data, bytes_read, self->base.custom_api.args);
        break;
    default:
        self->base.custom_api.handler(self, req->uri, strlen(req->uri), "UNKNOWN", req_data, bytes_read, self->base.custom_api.args);
        break;
    }

    if (self->resp_size == 0)
    {
        xEventGroupClearBits(self->event_group, CIOT_HTTP_SERVER_RESP_READY_BIT);
        xEventGroupWaitBits(
            self->event_group,
            CIOT_HTTP_SERVER_RESP_READY_BIT,
            pdTRUE,
            pdFALSE,
            pdMS_TO_TICKS(CIOT_CONFIG_HTTP_SERVER_TIMEOUT_MS));
    }

    if (self->resp_size > 0)
    {
        CIOT_LOGI(TAG, "Resp OK");
        httpd_resp_set_status(req, HTTPD_200);
        httpd_resp_set_type(req, HTTPD_TYPE_OCTET);
#ifdef CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", CIOT_CONFIG_HTTP_SERVER_ALLOW_ORIGIN);
#endif
        httpd_resp_send(req, (const char *)self->resp, self->resp_size);
        self->resp_size = 0;
    }
    else
    {
        CIOT_LOGW(TAG, "Timeout waiting for response");
        httpd_resp_send_500(req);
    }

    return CIOT_ERR_OK;
}

static httpd_method_t http_method_from_str(const char *method)
{
    if (method == NULL)
    {
        return HTTP_POST;
    }
    if (strcmp(method, "GET") == 0) return HTTP_GET;
    if (strcmp(method, "PUT") == 0) return HTTP_PUT;
    if (strcmp(method, "DELETE") == 0) return HTTP_DELETE;
    if (strcmp(method, "PATCH") == 0) return HTTP_PATCH;
    if (strcmp(method, "HEAD") == 0) return HTTP_HEAD;
    if (strcmp(method, "OPTIONS") == 0) return HTTP_OPTIONS;
    return HTTP_POST;
}

static esp_err_t ciot_http_server_upload_handler(httpd_req_t *req)
{
    ciot_http_server_t self = (ciot_http_server_t)req->user_ctx;

    if (self == NULL)
    {
        CIOT_LOGE(TAG, "Null context");
        return ESP_FAIL;
    }

    ciot_http_server_upload_api_t *upload_api = &self->base.upload_api;

    size_t remaining = req->content_len;
    if (remaining == 0 || remaining > upload_api->max_size)
    {
        CIOT_LOGW(TAG, "Upload rejected: content_len %d, max %d", (int)remaining, (int)upload_api->max_size);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid content length");
        return ESP_OK;
    }

    uint8_t *buf = malloc(remaining);
    if (buf == NULL)
    {
        CIOT_LOGE(TAG, "Failed to allocate %d bytes for upload", (int)remaining);
        httpd_resp_send_500(req);
        return ESP_OK;
    }

    size_t received = 0;
    while (received < remaining)
    {
        int ret = httpd_req_recv(req, (char *)(buf + received), remaining - received);
        if (ret <= 0)
        {
            CIOT_LOGE(TAG, "Failed to read upload body: %d", ret);
            free(buf);
            if (ret == HTTPD_SOCK_ERR_TIMEOUT)
            {
                httpd_resp_send_408(req);
            }
            else
            {
                httpd_resp_send_500(req);
            }
            return ESP_OK;
        }
        received += ret;
    }

    ciot_err_t err = upload_api->handler(upload_api->args, buf, received);
    free(buf);

    if (err == CIOT_ERR_OK)
    {
        httpd_resp_set_status(req, HTTPD_200);
        httpd_resp_send(req, NULL, 0);
    }
    else
    {
        CIOT_LOGW(TAG, "Upload handler rejected payload: %s", ciot_err_to_message(err));
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, ciot_err_to_message(err));
    }

    return ESP_OK;
}

#endif //! CIOT_CONFIG_FEATURE_HTTP_SERVER == 1