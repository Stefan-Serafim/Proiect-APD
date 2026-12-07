#include "ws_handler.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "cJSON.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#include "esp_random.h"
#else
#include "esp_system.h"
#endif
#include "espnow_link.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#define WS_MAX_CLIENTS   8
#define WS_MAX_FRAME_LEN 1024u
#define WS_CORR_CAP      32u
#define WS_CLIENT_ID_MAX 48u

static const char *TAG = "ws_handler";
static httpd_handle_t s_server = NULL;
static int s_clients[WS_MAX_CLIENTS];
static SemaphoreHandle_t s_ws_mutex = NULL;

typedef struct {
    uint32_t msg_id;
    char client_id[WS_CLIENT_ID_MAX];
} ws_corr_entry_t;

static ws_corr_entry_t s_corr[WS_CORR_CAP];
static size_t s_corr_head = 0;
static uint32_t s_boot_nonce = 0;

typedef struct {
    httpd_handle_t hd;
    int fd;
    size_t len;
    char *payload;
} ws_async_send_t;

static void format_mac(char *out, size_t n, const uint8_t mac[APP_MAC_LEN])
{
    snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static bool add_client(int fd)
{
    if (!s_ws_mutex || fd < 0) return false;
    xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
    bool exists = false;
    int free_idx = -1;
    for (int i = 0; i < WS_MAX_CLIENTS; ++i) {
        if (s_clients[i] == fd) {
            exists = true;
            break;
        }
        if (s_clients[i] < 0 && free_idx < 0) {
            free_idx = i;
        }
    }
    bool added = false;
    if (!exists && free_idx >= 0) {
        s_clients[free_idx] = fd;
        added = true;
    }
    xSemaphoreGive(s_ws_mutex);
    return added;
}

static void remove_client(int fd)
{
    if (!s_ws_mutex || fd < 0) return;
    xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
    for (int i = 0; i < WS_MAX_CLIENTS; ++i) {
        if (s_clients[i] == fd) {
            s_clients[i] = -1;
        }
    }
    xSemaphoreGive(s_ws_mutex);
}

void ws_handler_register_client_msg_id(uint32_t msg_id, const char *client_id)
{
    if (!s_ws_mutex || !client_id || !client_id[0]) return;
    xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
    s_corr[s_corr_head].msg_id = msg_id;
    snprintf(s_corr[s_corr_head].client_id, sizeof(s_corr[s_corr_head].client_id), "%s", client_id);
    s_corr_head = (s_corr_head + 1u) % WS_CORR_CAP;
    xSemaphoreGive(s_ws_mutex);
}

static void resolve_client_msg_id(uint32_t msg_id, char *out, size_t out_cap)
{
    if (!out || out_cap == 0) return;
    bool found = false;
    if (s_ws_mutex) {
        xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
        for (size_t i = 0; i < WS_CORR_CAP; ++i) {
            const size_t idx = (s_corr_head + WS_CORR_CAP - 1u - i) % WS_CORR_CAP;
            if (s_corr[idx].msg_id == msg_id && s_corr[idx].client_id[0] != '\0') {
                snprintf(out, out_cap, "%s", s_corr[idx].client_id);
                found = true;
                break;
            }
        }
        xSemaphoreGive(s_ws_mutex);
    }
    if (!found) {
        snprintf(out, out_cap, "msg_%" PRIu32, msg_id);
    }
}

static void wire_id(const chat_message_t *m, char *out, size_t out_cap)
{
    if (!m || !out || out_cap == 0) return;
    if (m->is_outgoing) {
        resolve_client_msg_id(m->msg_id, out, out_cap);
    } else {
        snprintf(out, out_cap, "rx_%08x_%u", (unsigned)s_boot_nonce, (unsigned)m->msg_id);
    }
}

static void ws_async_send_worker(void *arg)
{
    ws_async_send_t *item = (ws_async_send_t *)arg;
    if (!item) return;

    if (s_server && s_server == item->hd &&
        httpd_ws_get_fd_info(item->hd, item->fd) == HTTPD_WS_CLIENT_WEBSOCKET) {
        httpd_ws_frame_t pkt = {};
        pkt.final = true;
        pkt.fragmented = false;
        pkt.type = HTTPD_WS_TYPE_TEXT;
        pkt.payload = (uint8_t *)item->payload;
        pkt.len = item->len;
        if (httpd_ws_send_frame_async(item->hd, item->fd, &pkt) != ESP_OK) {
            remove_client(item->fd);
        }
    } else {
        remove_client(item->fd);
    }
    free(item);
}

static void send_json_to_fd(int fd, const char *json)
{
    if (!s_server || fd < 0 || !json) return;
    const size_t len = strlen(json);
    ws_async_send_t *item = (ws_async_send_t *)malloc(sizeof(ws_async_send_t) + len + 1u);
    if (!item) return;

    item->hd = s_server;
    item->fd = fd;
    item->len = len;
    item->payload = (char *)(item + 1);
    memcpy(item->payload, json, len + 1u);

    if (httpd_queue_work(s_server, ws_async_send_worker, item) != ESP_OK) {
        free(item);
        remove_client(fd);
    }
}

static void broadcast_json(const char *json)
{
    if (!s_server || !s_ws_mutex || !json) return;
    int fds[WS_MAX_CLIENTS];
    xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
    memcpy(fds, s_clients, sizeof(fds));
    xSemaphoreGive(s_ws_mutex);

    for (int i = 0; i < WS_MAX_CLIENTS; ++i) {
        if (fds[i] >= 0) {
            send_json_to_fd(fds[i], json);
        }
    }
}

static void send_error_to_fd(int fd, const char *err_msg)
{
    cJSON *resp = cJSON_CreateObject();
    if (!resp) return;
    cJSON_AddStringToObject(resp, "type", "error");
    cJSON_AddStringToObject(resp, "error", err_msg ? err_msg : "Unknown error");
    char *out = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    if (out) {
        send_json_to_fd(fd, out);
        free(out);
    }
}

static cJSON *message_to_json(const chat_message_t *m)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj || !m) return obj;

    char corr_id[WS_CLIENT_ID_MAX];
    wire_id(m, corr_id, sizeof(corr_id));

    cJSON_AddStringToObject(obj, "id", corr_id);
    cJSON_AddNumberToObject(obj, "msg_id", (double)m->msg_id);
    cJSON_AddNumberToObject(obj, "sequence", m->sequence);
    cJSON_AddNumberToObject(obj, "sender_id", m->sender_id);
    cJSON_AddStringToObject(obj, "sender_name", m->sender_name);
    cJSON_AddStringToObject(obj, "sender", m->is_outgoing ? "self" : m->sender_name);
    cJSON_AddBoolToObject(obj, "is_outgoing", m->is_outgoing);
    cJSON_AddStringToObject(obj, "status", msg_status_name(m->status));
    cJSON_AddNumberToObject(obj, "retries", m->retries_used);
    cJSON_AddNumberToObject(obj, "rtt_ms", m->rtt_ms);
    cJSON_AddNumberToObject(obj, "rttMs", m->rtt_ms);
    cJSON_AddNumberToObject(obj, "rssi", m->rssi);
    cJSON_AddNumberToObject(obj, "timestamp_ms", (double)m->timestamp_ms);
    cJSON_AddNumberToObject(obj, "timestamp", (double)m->timestamp_ms);
    cJSON_AddStringToObject(obj, "text", m->text);
    return obj;
}

static cJSON *peer_to_json(const chat_peer_t *p, uint8_t active_id)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj || !p) return obj;
    char mac[20];
    format_mac(mac, sizeof(mac), p->mac);
    cJSON_AddNumberToObject(obj, "node_id", p->node_id);
    cJSON_AddStringToObject(obj, "name", p->name);
    cJSON_AddStringToObject(obj, "mac", mac);
    cJSON_AddBoolToObject(obj, "online", p->online);
    cJSON_AddBoolToObject(obj, "active", p->node_id == active_id);
    cJSON_AddNumberToObject(obj, "rssi", p->rssi);
    cJSON_AddNumberToObject(obj, "last_seen_ms", (double)p->last_seen_ms);
    return obj;
}

static cJSON *test_summary_to_json(const test_summary_t *s, const char *type_name)
{
    cJSON *obj = cJSON_CreateObject();
    if (!obj || !s) return obj;
    cJSON_AddStringToObject(obj, "type", type_name);
    cJSON_AddBoolToObject(obj, "running", s->running);
    cJSON_AddNumberToObject(obj, "total", s->total_count);
    cJSON_AddNumberToObject(obj, "completed", s->completed_count);
    cJSON_AddNumberToObject(obj, "acked_first", s->acked_first_try);
    cJSON_AddNumberToObject(obj, "retried_ok", s->retried_ok);
    cJSON_AddNumberToObject(obj, "lost", s->lost);
    const float loss_pct = s->completed_count ? (100.0f * (float)s->lost / (float)s->completed_count) : 0.0f;
    cJSON_AddNumberToObject(obj, "loss_pct", loss_pct);
    cJSON_AddNumberToObject(obj, "avg_rtt_ms", s->avg_rtt_ms);
    cJSON_AddNumberToObject(obj, "min_rtt_ms", s->min_rtt_ms);
    cJSON_AddNumberToObject(obj, "max_rtt_ms", s->max_rtt_ms);
    cJSON_AddNumberToObject(obj, "median_rtt_ms", s->median_rtt_ms);
    cJSON_AddNumberToObject(obj, "p95_rtt_ms", s->p95_rtt_ms);
    cJSON_AddNumberToObject(obj, "stddev_rtt_ms", s->stddev_rtt_ms);
    cJSON_AddNumberToObject(obj, "avg_rssi", s->avg_rssi);
    cJSON_AddNumberToObject(obj, "duration_s", s->duration_s);
    cJSON_AddNumberToObject(obj, "sample_count", (double)s->sample_count);
    return obj;
}

static char *build_peer_status_json(const chat_peer_t *peer)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON_AddStringToObject(root, "type", "peer_status");
    cJSON_AddBoolToObject(root, "online", peer != NULL && peer->online);
    cJSON_AddNumberToObject(root, "node_id", peer ? peer->node_id : 0);
    cJSON_AddStringToObject(root, "name", peer ? peer->name : "");
    cJSON_AddNumberToObject(root, "rssi", peer ? peer->rssi : 0);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

char *ws_build_status_json(void)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;

    char ap_ip[16] = "192.168.4.1";
    (void)espnow_link_get_ap_ip(ap_ip, sizeof(ap_ip));

    cJSON_AddStringToObject(root, "type", "status");
    cJSON_AddNumberToObject(root, "node_id", CONFIG_APP_NODE_ID);
    cJSON_AddStringToObject(root, "node_name", CONFIG_APP_NODE_NAME);
    cJSON_AddStringToObject(root, "ap_ssid", CONFIG_APP_AP_SSID);
    cJSON_AddStringToObject(root, "ap_ip", ap_ip);
    cJSON_AddNumberToObject(root, "channel", espnow_link_get_channel());
    cJSON_AddNumberToObject(root, "ap_clients", espnow_link_get_ap_client_count());
    cJSON_AddNumberToObject(root, "espnow_peers", espnow_link_get_peer_count());
    cJSON_AddNumberToObject(root, "espnow_encrypted_peers", espnow_link_get_encrypted_peer_count());
    cJSON_AddNumberToObject(root, "pending_queue", (double)message_queue_pending_count());

    uint8_t mac[APP_MAC_LEN];
    espnow_link_get_sta_mac(mac);
    char mac_str[20];
    format_mac(mac_str, sizeof(mac_str), mac);
    cJSON_AddStringToObject(root, "sta_mac", mac_str);

    chat_peer_t peer = {};
    const bool have_peer = retry_manager_get_active_peer(&peer);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddBoolToObject(p, "discovered", have_peer);
    cJSON_AddBoolToObject(p, "online", have_peer && peer.online);
    cJSON_AddNumberToObject(p, "node_id", have_peer ? peer.node_id : 0);
    cJSON_AddStringToObject(p, "name", have_peer ? peer.name : "");
    cJSON_AddNumberToObject(p, "rssi", have_peer ? peer.rssi : 0);
    cJSON_AddItemToObject(root, "peer", p);

    messaging_stats_t st = {};
    retry_manager_get_stats(&st);
    cJSON *st_obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(st_obj, "tx_sent", st.tx_sent);
    cJSON_AddNumberToObject(st_obj, "tx_acked_first", st.tx_acked_first);
    cJSON_AddNumberToObject(st_obj, "tx_retried_ack", st.tx_retried_ack);
    cJSON_AddNumberToObject(st_obj, "tx_retransmissions", st.tx_retransmissions);
    cJSON_AddNumberToObject(st_obj, "tx_failed", st.tx_failed);
    cJSON_AddNumberToObject(st_obj, "rx_received", st.rx_received);
    cJSON_AddNumberToObject(st_obj, "rx_duplicates", st.rx_duplicates);
    cJSON_AddNumberToObject(st_obj, "sim_loss_pct", st.sim_loss_pct);
    cJSON_AddItemToObject(root, "stats", st_obj);

    espnow_link_stats_t r_st = {};
    espnow_link_get_stats(&r_st);
    cJSON *radio_obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(radio_obj, "tx_sent", r_st.tx_sent);
    cJSON_AddNumberToObject(radio_obj, "tx_ok", r_st.tx_ok);
    cJSON_AddNumberToObject(radio_obj, "tx_fail", r_st.tx_fail);
    cJSON_AddNumberToObject(radio_obj, "rx_received", r_st.rx_received);
    cJSON_AddNumberToObject(radio_obj, "rx_dropped", r_st.rx_dropped);
    cJSON_AddNumberToObject(radio_obj, "rx_invalid", r_st.rx_invalid);
    cJSON_AddItemToObject(root, "radio", radio_obj);

    test_summary_t ts = {};
    retry_manager_get_test_summary(&ts);
    cJSON_AddItemToObject(root, "last_test", test_summary_to_json(&ts, "summary"));

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

char *ws_build_history_json(void)
{
    chat_message_t *msgs = (chat_message_t *)calloc(MSG_HISTORY_CAPACITY, sizeof(chat_message_t));
    if (!msgs) return NULL;
    const size_t n = message_queue_get_history(msgs, MSG_HISTORY_CAPACITY);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        free(msgs);
        return NULL;
    }
    cJSON_AddStringToObject(root, "type", "history");
    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < n; ++i) {
        cJSON_AddItemToArray(arr, message_to_json(&msgs[i]));
    }
    free(msgs);
    cJSON_AddItemToObject(root, "messages", arr);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

char *ws_build_peers_json(void)
{
    chat_peer_t peers[CHAT_MAX_PEERS] = {};
    const size_t n = retry_manager_get_peers(peers, CHAT_MAX_PEERS);
    chat_peer_t active = {};
    const bool have_active = retry_manager_get_active_peer(&active);
    const uint8_t active_id = have_active ? active.node_id : 0;

    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON_AddStringToObject(root, "type", "peers");
    cJSON_AddNumberToObject(root, "active_peer_id", active_id);

    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < n; ++i) {
        cJSON_AddItemToArray(arr, peer_to_json(&peers[i], active_id));
    }
    cJSON_AddItemToObject(root, "peers", arr);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

void ws_handler_init(httpd_handle_t server)
{
    s_server = server;
    s_boot_nonce = esp_random();
    if (!s_ws_mutex) {
        s_ws_mutex = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
    for (int i = 0; i < WS_MAX_CLIENTS; ++i) {
        s_clients[i] = -1;
    }
    memset(s_corr, 0, sizeof(s_corr));
    s_corr_head = 0;
    xSemaphoreGive(s_ws_mutex);
}

void ws_handler_deinit(void)
{
    s_server = NULL;
    if (s_ws_mutex) {
        xSemaphoreTake(s_ws_mutex, portMAX_DELAY);
        for (int i = 0; i < WS_MAX_CLIENTS; ++i) {
            s_clients[i] = -1;
        }
        xSemaphoreGive(s_ws_mutex);
    }
}

void ws_handler_on_close(httpd_handle_t hd, int sockfd)
{
    (void)hd;
    remove_client(sockfd);
    close(sockfd);
}

void ws_handler_broadcast_msg_event(msg_event_type_t event, const chat_message_t *msg, void *ctx)
{
    (void)ctx;
    if (!s_server) return;

    if (event == MSG_EVENT_HISTORY_CLEARED) {
        broadcast_json("{\"type\":\"history_cleared\"}");
        return;
    }
    if (!msg) return;

    // 1. Standard EMB-3 / ui.js payload
    cJSON *root = cJSON_CreateObject();
    if (root) {
        cJSON_AddStringToObject(root, "type",
                                (event == MSG_EVENT_ADDED) ? "message" : "status_update");
        cJSON_AddItemToObject(root, "message", message_to_json(msg));
        char *json = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (json) {
            broadcast_json(json);
            free(json);
        }
    }

    // 2. client.js compatible event frames
    if (event == MSG_EVENT_ADDED && !msg->is_outgoing) {
        cJSON *chat = cJSON_CreateObject();
        if (chat) {
            char srv_id[WS_CLIENT_ID_MAX];
            wire_id(msg, srv_id, sizeof(srv_id));
            cJSON_AddStringToObject(chat, "type", "chat");
            cJSON_AddStringToObject(chat, "id", srv_id);
            cJSON_AddNumberToObject(chat, "msg_id", (double)msg->msg_id);
            cJSON_AddStringToObject(chat, "text", msg->text);
            cJSON_AddStringToObject(chat, "sender", msg->sender_name);
            cJSON_AddNumberToObject(chat, "sender_id", msg->sender_id);
            cJSON_AddNumberToObject(chat, "timestamp", (double)msg->timestamp_ms);
            cJSON_AddNumberToObject(chat, "timestamp_ms", (double)msg->timestamp_ms);
            cJSON_AddNumberToObject(chat, "rssi", msg->rssi);
            char *chat_json = cJSON_PrintUnformatted(chat);
            cJSON_Delete(chat);
            if (chat_json) {
                ESP_LOGI(TAG, "push chat id=%s", srv_id);
                broadcast_json(chat_json);
                free(chat_json);
            }
        }
    } else if (event == MSG_EVENT_STATUS_CHANGED && msg->is_outgoing) {
        char corr_id[WS_CLIENT_ID_MAX];
        resolve_client_msg_id(msg->msg_id, corr_id, sizeof(corr_id));
        cJSON *st = cJSON_CreateObject();
        if (st) {
            cJSON_AddStringToObject(st, "type", "status");
            cJSON_AddStringToObject(st, "id", corr_id);
            cJSON_AddNumberToObject(st, "msg_id", (double)msg->msg_id);
            cJSON_AddStringToObject(st, "status", msg_status_name(msg->status));
            cJSON *extra = cJSON_CreateObject();
            cJSON_AddNumberToObject(extra, "retries", msg->retries_used);
            cJSON_AddNumberToObject(extra, "rttMs", msg->rtt_ms);
            cJSON_AddNumberToObject(extra, "rssi", msg->rssi);
            cJSON_AddItemToObject(st, "extra", extra);
            char *st_json = cJSON_PrintUnformatted(st);
            cJSON_Delete(st);
            if (st_json) {
                broadcast_json(st_json);
                free(st_json);
            }
        }
        ws_handler_broadcast_status();
    }
}

void ws_handler_broadcast_peer_event(const chat_peer_t *peer, void *ctx)
{
    (void)ctx;
    if (!s_server) return;

    chat_peer_t active = {};
    const chat_peer_t *target = peer;
    if (!target && retry_manager_get_active_peer(&active)) {
        target = &active;
    }
    char *p_json = build_peer_status_json(target);
    if (p_json) {
        broadcast_json(p_json);
        free(p_json);
    }
    ws_handler_broadcast_status();
}

void ws_handler_broadcast_test_event(const test_summary_t *summary, bool finished, void *ctx)
{
    (void)ctx;
    if (!s_server || !summary) return;
    cJSON *obj = test_summary_to_json(summary, finished ? "test_result" : "test_progress");
    if (!obj) return;
    char *json = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (json) {
        broadcast_json(json);
        free(json);
    }
}

void ws_handler_broadcast_status(void)
{
    if (!s_server) return;
    char *json = ws_build_status_json();
    if (json) {
        broadcast_json(json);
        free(json);
    }
}

static esp_err_t send_to_optional_peer(const cJSON *root, const char *text, uint32_t *out_msg_id)
{
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(root, "to");
    if (cJSON_IsNumber(to) && to->valueint > 0 && to->valueint < 255) {
        chat_peer_t peers[CHAT_MAX_PEERS];
        const size_t n = retry_manager_get_peers(peers, CHAT_MAX_PEERS);
        for (size_t i = 0; i < n; ++i) {
            if (peers[i].node_id == (uint8_t)to->valueint) {
                return retry_manager_send_text_to(peers[i].mac, text, out_msg_id);
            }
        }
        return ESP_ERR_NOT_FOUND;
    }
    return retry_manager_send_text(text, out_msg_id);
}

static void handle_ws_command(int fd, const char *payload, size_t len)
{
    char *buf = (char *)malloc(len + 1u);
    if (!buf) return;
    memcpy(buf, payload, len);
    buf[len] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) {
        send_error_to_fd(fd, "Invalid JSON");
        return;
    }

    const cJSON *type = cJSON_GetObjectItemCaseSensitive(root, "type");
    if (!cJSON_IsString(type) || !type->valuestring) {
        cJSON_Delete(root);
        send_error_to_fd(fd, "Missing command type");
        return;
    }

    const char *cmd = type->valuestring;
    if (strcmp(cmd, "send_text") == 0 || strcmp(cmd, "send") == 0) {
        const cJSON *txt = cJSON_GetObjectItemCaseSensitive(root, "text");
        const cJSON *cid = cJSON_GetObjectItemCaseSensitive(root, "id");
        const char *client_id = (cJSON_IsString(cid) && cid->valuestring) ? cid->valuestring : NULL;

        if (!cJSON_IsString(txt) || !txt->valuestring) {
            send_error_to_fd(fd, "Missing text field");
        } else {
            uint32_t msg_id = 0;
            const esp_err_t err = send_to_optional_peer(root, txt->valuestring, &msg_id);
            if (err == ESP_OK) {
                ESP_LOGI(TAG, "WS send queued msg_id=0x%08" PRIx32 " (len=%u)",
                         msg_id, (unsigned)strlen(txt->valuestring));
                if (client_id) {
                    ws_handler_register_client_msg_id(msg_id, client_id);
                }
                cJSON *ack = cJSON_CreateObject();
                if (ack) {
                    cJSON_AddStringToObject(ack, "type", "send_ack");
                    cJSON_AddBoolToObject(ack, "ok", true);
                    cJSON_AddNumberToObject(ack, "msg_id", (double)msg_id);
                    if (client_id) {
                        cJSON_AddStringToObject(ack, "id", client_id);
                    }
                    char *out = cJSON_PrintUnformatted(ack);
                    cJSON_Delete(ack);
                    if (out) {
                        send_json_to_fd(fd, out);
                        free(out);
                    }
                }
            } else {
                ESP_LOGW(TAG, "WS send failed: %s", esp_err_to_name(err));
                send_error_to_fd(fd, esp_err_to_name(err));
                if (client_id) {
                    cJSON *fail = cJSON_CreateObject();
                    if (fail) {
                        cJSON_AddStringToObject(fail, "type", "status");
                        cJSON_AddStringToObject(fail, "id", client_id);
                        cJSON_AddStringToObject(fail, "status", "failed");
                        char *out = cJSON_PrintUnformatted(fail);
                        cJSON_Delete(fail);
                        if (out) {
                            send_json_to_fd(fd, out);
                            free(out);
                        }
                    }
                }
            }
        }
    } else if (strcmp(cmd, "sync_request") == 0 || strcmp(cmd, "get_history") == 0) {
        char *hist = ws_build_history_json();
        if (hist) {
            send_json_to_fd(fd, hist);
            free(hist);
        }
        char *st = ws_build_status_json();
        if (st) {
            send_json_to_fd(fd, st);
            free(st);
        }
        chat_peer_t peer = {};
        const bool have_peer = retry_manager_get_active_peer(&peer);
        char *p_json = build_peer_status_json(have_peer ? &peer : NULL);
        if (p_json) {
            send_json_to_fd(fd, p_json);
            free(p_json);
        }
    } else if (strcmp(cmd, "get_status") == 0) {
        char *st = ws_build_status_json();
        if (st) {
            send_json_to_fd(fd, st);
            free(st);
        }
    } else if (strcmp(cmd, "get_peers") == 0) {
        char *peers = ws_build_peers_json();
        if (peers) {
            send_json_to_fd(fd, peers);
            free(peers);
        }
    } else if (strcmp(cmd, "select_peer") == 0) {
        const cJSON *nid = cJSON_GetObjectItemCaseSensitive(root, "node_id");
        if (cJSON_IsNumber(nid) && nid->valueint > 0 && nid->valueint < 255 &&
            retry_manager_select_peer_by_id((uint8_t)nid->valueint)) {
            ws_handler_broadcast_peer_event(NULL, NULL);
        } else {
            send_error_to_fd(fd, "Peer not found");
        }
    } else if (strcmp(cmd, "run_test") == 0) {
        const cJSON *cnt = cJSON_GetObjectItemCaseSensitive(root, "count");
        const cJSON *rel = cJSON_GetObjectItemCaseSensitive(root, "reliable");
        const unsigned count = cJSON_IsNumber(cnt) ? (unsigned)cnt->valueint : 100u;
        const bool reliable = cJSON_IsBool(rel) ? cJSON_IsTrue(rel) : true;
        const esp_err_t err = retry_manager_start_test(count, reliable);
        if (err != ESP_OK) {
            send_error_to_fd(fd, err == ESP_ERR_NOT_FOUND ? "No peer discovered yet" : esp_err_to_name(err));
        }
    } else if (strcmp(cmd, "set_loss") == 0) {
        const cJSON *pct = cJSON_GetObjectItemCaseSensitive(root, "percent");
        if (cJSON_IsNumber(pct)) {
            int p = pct->valueint;
            if (p < 0) p = 0;
            if (p > 100) p = 100;
            retry_manager_set_loss_percent((unsigned)p);
            ws_handler_broadcast_status();
        }
    } else if (strcmp(cmd, "drop_next_ack") == 0) {
        retry_manager_drop_next_ack();
        send_json_to_fd(fd, "{\"type\":\"notice\",\"text\":\"Next incoming DATA ACK will be dropped once.\"}");
    } else if (strcmp(cmd, "clear_history") == 0) {
        message_queue_clear_history();
    } else {
        send_error_to_fd(fd, "Unknown command");
    }

    cJSON_Delete(root);
}

esp_err_t ws_handler_endpoint(httpd_req_t *req)
{
    const int fd = httpd_req_to_sockfd(req);

    if (req->method == HTTP_GET) {
        if (add_client(fd)) {
            ESP_LOGI(TAG, "WS client connected (fd=%d)", fd);
        }

        char *st = ws_build_status_json();
        if (st) {
            send_json_to_fd(fd, st);
            free(st);
        }
        chat_peer_t peer = {};
        const bool have_peer = retry_manager_get_active_peer(&peer);
        char *p_json = build_peer_status_json(have_peer ? &peer : NULL);
        if (p_json) {
            send_json_to_fd(fd, p_json);
            free(p_json);
        }
        return ESP_OK;
    }

    httpd_ws_frame_t ws_pkt = {};
    esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);
    if (ret != ESP_OK) {
        remove_client(fd);
        return ret;
    }

    if (ws_pkt.type == HTTPD_WS_TYPE_CLOSE) {
        uint8_t close_buf[128] = {};
        if (ws_pkt.len > 0 && ws_pkt.len <= sizeof(close_buf)) {
            ws_pkt.payload = close_buf;
            (void)httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
        }
        remove_client(fd);
        httpd_ws_frame_t close_ack = {};
        close_ack.type = HTTPD_WS_TYPE_CLOSE;
        close_ack.final = true;
        (void)httpd_ws_send_frame(req, &close_ack);
        return ESP_OK;
    }

    /* In ESP-IDF >= 6.x, httpd_uri skips calling uri->handler on GET /ws handshake,
     * so register the active WS client when its first frame arrives. */
    if (add_client(fd)) {
        ESP_LOGI(TAG, "WS client connected (fd=%d)", fd);
    }

    if (ws_pkt.type == HTTPD_WS_TYPE_PING) {
        if (ws_pkt.len > 125) {
            remove_client(fd);
            return ESP_ERR_INVALID_SIZE;
        }
        uint8_t ping_buf[128] = {};
        if (ws_pkt.len > 0) {
            ws_pkt.payload = ping_buf;
            ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
            if (ret != ESP_OK) return ret;
        }
        ws_pkt.type = HTTPD_WS_TYPE_PONG;
        return httpd_ws_send_frame(req, &ws_pkt);
    }

    if (ws_pkt.type == HTTPD_WS_TYPE_PONG) {
        uint8_t pong_buf[128] = {};
        if (ws_pkt.len > 0 && ws_pkt.len <= sizeof(pong_buf)) {
            ws_pkt.payload = pong_buf;
            (void)httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
        }
        return ESP_OK;
    }

    if (ws_pkt.len > WS_MAX_FRAME_LEN) {
        ESP_LOGW(TAG, "WS frame too large (%u bytes) from fd=%d", (unsigned)ws_pkt.len, fd);
        send_error_to_fd(fd, "Frame too large");
        remove_client(fd);
        return ESP_ERR_INVALID_SIZE;
    }

    if (ws_pkt.len == 0) {
        return ESP_OK;
    }

    uint8_t *buf = (uint8_t *)calloc(1u, ws_pkt.len + 1u);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    ws_pkt.payload = buf;
    ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
    if (ret == ESP_OK && ws_pkt.type == HTTPD_WS_TYPE_TEXT) {
        handle_ws_command(fd, (const char *)buf, ws_pkt.len);
    }
    free(buf);
    return ret;
}
