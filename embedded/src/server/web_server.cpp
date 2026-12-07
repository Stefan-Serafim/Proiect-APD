#include "web_server.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "espnow_link.h"
#include "message_queue.h"
#include "packet_codec.h"
#include "retry_manager.h"
#include "ws_handler.h"

static const char *TAG = "web_server";
static const char *WWW_PARTITION = "www";
static const char *WWW_BASE_PATH = "/www";
static httpd_handle_t s_httpd = NULL;
static bool s_www_mounted = false;

static const char *mime_type_for(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (strcmp(ext, ".html") == 0) return "text/html; charset=utf-8";
    if (strcmp(ext, ".css") == 0)  return "text/css; charset=utf-8";
    if (strcmp(ext, ".js") == 0)   return "application/javascript; charset=utf-8";
    if (strcmp(ext, ".json") == 0) return "application/json; charset=utf-8";
    if (strcmp(ext, ".csv") == 0)  return "text/csv; charset=utf-8";
    if (strcmp(ext, ".svg") == 0)  return "image/svg+xml";
    if (strcmp(ext, ".png") == 0)  return "image/png";
    if (strcmp(ext, ".ico") == 0)  return "image/x-icon";
    return "text/plain; charset=utf-8";
}

static esp_err_t send_json_response(httpd_req_t *req, const char *status, const char *json)
{
    if (status) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_json_error(httpd_req_t *req, const char *status, const char *err_msg)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }
    cJSON_AddBoolToObject(obj, "ok", false);
    cJSON_AddStringToObject(obj, "error", err_msg ? err_msg : "Error");
    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (!json) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }
    const esp_err_t ret = send_json_response(req, status, json);
    free(json);
    return ret;
}

static esp_err_t send_file(httpd_req_t *req, const char *fs_path)
{
    FILE *f = fopen(fs_path, "rb");
    if (!f) {
        return ESP_ERR_NOT_FOUND;
    }

    const size_t chunk_cap = 2048;
    char *chunk = (char *)malloc(chunk_cap);
    if (!chunk) {
        fclose(f);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }

    httpd_resp_set_type(req, mime_type_for(fs_path));
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    size_t read_bytes;
    while ((read_bytes = fread(chunk, 1, chunk_cap, f)) > 0) {
        if (httpd_resp_send_chunk(req, chunk, (ssize_t)read_bytes) != ESP_OK) {
            free(chunk);
            fclose(f);
            httpd_resp_send_chunk(req, NULL, 0);
            return ESP_FAIL;
        }
    }
    free(chunk);
    fclose(f);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t captive_redirect_handler(httpd_req_t *req)
{
    char ap_ip[16] = "192.168.4.1";
    (void)espnow_link_get_ap_ip(ap_ip, sizeof(ap_ip));

    char location[40];
    snprintf(location, sizeof(location), "http://%s/", ap_ip);

    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", location);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, "Redirecting to ESP32 Chat...", HTTPD_RESP_USE_STRLEN);
}

static bool is_local_host_header(httpd_req_t *req)
{
    char host[64] = {};
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) {
        return true;
    }
    char *colon = strchr(host, ':');
    if (colon) {
        *colon = '\0';
    }
    char ap_ip[16] = "192.168.4.1";
    (void)espnow_link_get_ap_ip(ap_ip, sizeof(ap_ip));

    return (strcmp(host, ap_ip) == 0 ||
            strcmp(host, "192.168.4.1") == 0 ||
            strcmp(host, "localhost") == 0 ||
            strcmp(host, "127.0.0.1") == 0);
}

static esp_err_t api_status_handler(httpd_req_t *req)
{
    char *json = ws_build_status_json();
    if (!json) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }
    const esp_err_t ret = send_json_response(req, "200 OK", json);
    free(json);
    return ret;
}

static esp_err_t api_history_handler(httpd_req_t *req)
{
    char *json = ws_build_history_json();
    if (!json) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }
    const esp_err_t ret = send_json_response(req, "200 OK", json);
    free(json);
    return ret;
}

static esp_err_t api_peers_handler(httpd_req_t *req)
{
    char *json = ws_build_peers_json();
    if (!json) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }
    const esp_err_t ret = send_json_response(req, "200 OK", json);
    free(json);
    return ret;
}

static bool read_req_body(httpd_req_t *req, char *buf, size_t cap)
{
    if (req->content_len <= 0 || (size_t)req->content_len >= cap) {
        return false;
    }
    int remaining = req->content_len;
    int offset = 0;
    while (remaining > 0) {
        const int r = httpd_req_recv(req, buf + offset, remaining);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            return false;
        }
        offset += r;
        remaining -= r;
    }
    buf[offset] = '\0';
    return true;
}

static esp_err_t api_peer_select_handler(httpd_req_t *req)
{
    char body[128];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json_error(req, "400 Bad Request", "Invalid body");
    }
    cJSON *root = cJSON_Parse(body);
    if (!root) {
        return send_json_error(req, "400 Bad Request", "Invalid JSON");
    }
    const cJSON *nid = cJSON_GetObjectItemCaseSensitive(root, "node_id");
    bool ok = false;
    if (cJSON_IsNumber(nid) && nid->valueint > 0 && nid->valueint < 255) {
        ok = retry_manager_select_peer_by_id((uint8_t)nid->valueint);
    }
    cJSON_Delete(root);

    if (!ok) {
        return send_json_error(req, "404 Not Found", "Peer not found");
    }
    ws_handler_broadcast_peer_event(NULL, NULL);
    return send_json_response(req, "200 OK", "{\"ok\":true}");
}

static esp_err_t api_send_handler(httpd_req_t *req)
{
    char body[512];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json_error(req, "400 Bad Request", "Invalid or oversized body");
    }
    cJSON *root = cJSON_Parse(body);
    if (!root) {
        return send_json_error(req, "400 Bad Request", "Invalid JSON");
    }

    const cJSON *txt = cJSON_GetObjectItemCaseSensitive(root, "text");
    const cJSON *cid = cJSON_GetObjectItemCaseSensitive(root, "id");
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(root, "to");
    const char *client_id = (cJSON_IsString(cid) && cid->valuestring) ? cid->valuestring : NULL;

    uint32_t msg_id = 0;
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (cJSON_IsString(txt) && txt->valuestring) {
        if (cJSON_IsNumber(to) && to->valueint > 0 && to->valueint < 255) {
            chat_peer_t peers[CHAT_MAX_PEERS];
            const size_t n = retry_manager_get_peers(peers, CHAT_MAX_PEERS);
            err = ESP_ERR_NOT_FOUND;
            for (size_t i = 0; i < n; ++i) {
                if (peers[i].node_id == (uint8_t)to->valueint) {
                    err = retry_manager_send_text_to(peers[i].mac, txt->valuestring, &msg_id);
                    break;
                }
            }
        } else {
            err = retry_manager_send_text(txt->valuestring, &msg_id);
        }
    }

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "HTTP /api/send queued msg_id=0x%08" PRIx32, msg_id);
        if (client_id) {
            ws_handler_register_client_msg_id(msg_id, client_id);
        }
        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "ok", true);
        cJSON_AddNumberToObject(resp, "msg_id", (double)msg_id);
        cJSON_AddStringToObject(resp, "status", "queued");
        if (client_id) {
            cJSON_AddStringToObject(resp, "id", client_id);
        }
        char *out = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        cJSON_Delete(root);
        if (!out) {
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        }
        const esp_err_t ret = send_json_response(req, "200 OK", out);
        free(out);
        return ret;
    }

    cJSON_Delete(root);
    const char *http_status = (err == ESP_ERR_NO_MEM) ? "503 Service Unavailable" : "400 Bad Request";
    return send_json_error(req, http_status, esp_err_to_name(err));
}

static esp_err_t api_test_handler(httpd_req_t *req)
{
    char body[128] = {};
    unsigned count = 100;
    bool reliable = true;
    if (req->content_len > 0 && read_req_body(req, body, sizeof(body))) {
        cJSON *root = cJSON_Parse(body);
        if (root) {
            const cJSON *cnt = cJSON_GetObjectItemCaseSensitive(root, "count");
            const cJSON *rel = cJSON_GetObjectItemCaseSensitive(root, "reliable");
            if (cJSON_IsNumber(cnt)) count = (unsigned)cnt->valueint;
            if (cJSON_IsBool(rel)) reliable = cJSON_IsTrue(rel);
            cJSON_Delete(root);
        }
    }
    const esp_err_t err = retry_manager_start_test(count, reliable);
    if (err == ESP_OK) {
        return send_json_response(req, "200 OK", "{\"ok\":true}");
    }
    return send_json_error(req, "400 Bad Request",
                           err == ESP_ERR_NOT_FOUND ? "No peer discovered yet" : esp_err_to_name(err));
}

static esp_err_t api_sim_handler(httpd_req_t *req)
{
    char body[128];
    if (!read_req_body(req, body, sizeof(body))) {
        return send_json_error(req, "400 Bad Request", "Invalid body");
    }
    cJSON *root = cJSON_Parse(body);
    if (!root) {
        return send_json_error(req, "400 Bad Request", "Invalid JSON");
    }
    const cJSON *loss = cJSON_GetObjectItemCaseSensitive(root, "loss_percent");
    if (cJSON_IsNumber(loss)) {
        int p = loss->valueint;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        retry_manager_set_loss_percent((unsigned)p);
    }
    const cJSON *drop = cJSON_GetObjectItemCaseSensitive(root, "drop_next_ack");
    if (cJSON_IsBool(drop) && cJSON_IsTrue(drop)) {
        retry_manager_drop_next_ack();
    }
    cJSON_Delete(root);
    ws_handler_broadcast_status();
    return send_json_response(req, "200 OK", "{\"ok\":true}");
}

static esp_err_t api_clear_history_handler(httpd_req_t *req)
{
    message_queue_clear_history();
    return send_json_response(req, "200 OK", "{\"ok\":true}");
}

static esp_err_t api_metrics_csv_handler(httpd_req_t *req)
{
    const size_t cap = 20480;
    char *csv = (char *)malloc(cap);
    if (!csv) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }
    const size_t n = retry_manager_export_csv(csv, cap);
    httpd_resp_set_type(req, "text/csv; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"esp32_chat_metrics.csv\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const esp_err_t ret = httpd_resp_send(req, csv, (ssize_t)n);
    free(csv);
    return ret;
}

static esp_err_t api_not_found_handler(httpd_req_t *req)
{
    return send_json_error(req, "404 Not Found", "Unknown API endpoint");
}

static esp_err_t static_get_handler(httpd_req_t *req)
{
    if (!is_local_host_header(req)) {
        return captive_redirect_handler(req);
    }

    char uri_path[128];
    const char *q = strchr(req->uri, '?');
    const size_t raw_len = q ? (size_t)(q - req->uri) : strlen(req->uri);
    const size_t copy_len = raw_len < sizeof(uri_path) - 1 ? raw_len : sizeof(uri_path) - 1;
    memcpy(uri_path, req->uri, copy_len);
    uri_path[copy_len] = '\0';

    if (strcmp(uri_path, "/") == 0) {
        strcpy(uri_path, "/index.html");
    }

    if (strstr(uri_path, "..") != NULL) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad path");
    }

    char fs_path[160];
    snprintf(fs_path, sizeof(fs_path), "%s%s", WWW_BASE_PATH, uri_path);
    const esp_err_t res = send_file(req, fs_path);
    if (res == ESP_OK) {
        return ESP_OK;
    }
    if (res == ESP_FAIL) {
        return ESP_FAIL;
    }

    if (strcmp(uri_path, "/favicon.ico") == 0) {
        httpd_resp_set_status(req, "204 No Content");
        return httpd_resp_send(req, NULL, 0);
    }

    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "File not found");
}

esp_err_t web_server_start(void)
{
    if (s_httpd != NULL) {
        return ESP_OK;
    }

    if (!s_www_mounted) {
        esp_vfs_spiffs_conf_t spiffs_conf = {
            .base_path = WWW_BASE_PATH,
            .partition_label = WWW_PARTITION,
            .max_files = 8,
            .format_if_mount_failed = false,
        };
        const esp_err_t fs_err = esp_vfs_spiffs_register(&spiffs_conf);
        if (fs_err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to mount %s SPIFFS (%s)", WWW_BASE_PATH, esp_err_to_name(fs_err));
            return fs_err;
        }
        s_www_mounted = true;

        size_t total = 0;
        size_t used = 0;
        if (esp_spiffs_info(WWW_PARTITION, &total, &used) == ESP_OK) {
            ESP_LOGI(TAG, "SPIFFS /www mounted: %u / %u bytes used", (unsigned)used, (unsigned)total);
        }
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 24;
    config.max_open_sockets = 10;
    config.stack_size = 8192;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.close_fn = ws_handler_on_close;

    const esp_err_t err = httpd_start(&s_httpd, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start HTTP server (%s)", esp_err_to_name(err));
        return err;
    }

    ws_handler_init(s_httpd);

    const struct {
        const char *uri;
        httpd_method_t method;
        esp_err_t (*handler)(httpd_req_t *);
        bool is_ws;
    } routes[] = {
        { "/ws",                       HTTP_GET,  ws_handler_endpoint,      true  },
        { "/api/status",               HTTP_GET,  api_status_handler,       false },
        { "/api/info",                 HTTP_GET,  api_status_handler,       false },
        { "/api/history",              HTTP_GET,  api_history_handler,      false },
        { "/api/history/clear",        HTTP_POST, api_clear_history_handler,false },
        { "/api/peers",                HTTP_GET,  api_peers_handler,        false },
        { "/api/peer",                 HTTP_POST, api_peer_select_handler,  false },
        { "/api/send",                 HTTP_POST, api_send_handler,         false },
        { "/api/test",                 HTTP_POST, api_test_handler,         false },
        { "/api/sim",                  HTTP_POST, api_sim_handler,          false },
        { "/api/metrics.csv",          HTTP_GET,  api_metrics_csv_handler,  false },
        { "/api/*",                    HTTP_GET,  api_not_found_handler,    false },
        { "/api/*",                    HTTP_POST, api_not_found_handler,    false },
        { "/generate_204",             HTTP_GET,  captive_redirect_handler, false },
        { "/gen_204",                  HTTP_GET,  captive_redirect_handler, false },
        { "/hotspot-detect.html",      HTTP_GET,  captive_redirect_handler, false },
        { "/library/test/success.html",HTTP_GET,  captive_redirect_handler, false },
        { "/ncsi.txt",                 HTTP_GET,  captive_redirect_handler, false },
        { "/connecttest.txt",          HTTP_GET,  captive_redirect_handler, false },
        { "/*",                        HTTP_GET,  static_get_handler,       false },
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
        httpd_uri_t u = {};
        u.uri = routes[i].uri;
        u.method = routes[i].method;
        u.handler = routes[i].handler;
        u.is_websocket = routes[i].is_ws;
        u.handle_ws_control_frames = routes[i].is_ws;
        ESP_ERROR_CHECK(httpd_register_uri_handler(s_httpd, &u));
    }

    char ap_ip[16] = "192.168.4.1";
    (void)espnow_link_get_ap_ip(ap_ip, sizeof(ap_ip));
    ESP_LOGI(TAG, "HTTP + WebSocket server started on http://%s/", ap_ip);
    return ESP_OK;
}

esp_err_t web_server_stop(void)
{
    esp_err_t err = ESP_OK;
    if (s_httpd) {
        ws_handler_deinit();
        err = httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    if (s_www_mounted) {
        (void)esp_vfs_spiffs_unregister(WWW_PARTITION);
        s_www_mounted = false;
    }
    return err;
}
