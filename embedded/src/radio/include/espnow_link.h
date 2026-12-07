#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "packet_codec.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESPNOW_MAX_NEIGHBORS        16u
#define ESPNOW_HELLO_PERIOD_MS      2000u
#define ESPNOW_PRUNE_PERIOD_MS      1000u
#define ESPNOW_NEIGHBOR_TIMEOUT_MS  12000u

typedef struct {
    uint8_t src_mac[APP_MAC_LEN];
    int8_t rssi;
    uint16_t len;
    uint8_t data[APP_ESPNOW_FRAME_MAX];
} espnow_rx_item_t;

typedef struct {
    bool used;
    bool online;
    uint8_t node_id;
    uint8_t mac[APP_MAC_LEN];
    char name[16];
    int8_t rssi;
    uint32_t last_seen_ms;
    uint32_t age_ms;
} espnow_neighbor_t;

typedef struct {
    uint32_t tx_sent;
    uint32_t tx_callbacks;
    uint32_t tx_ok;
    uint32_t tx_fail;
    uint32_t rx_received;
    uint32_t rx_dropped;
    uint32_t rx_invalid;
} espnow_link_stats_t;

esp_err_t espnow_link_init(uint8_t channel, const char *ap_ssid, const char *ap_password);
esp_err_t espnow_link_deinit(void);
void espnow_link_set_node_info(uint8_t node_id, const char *node_name);
esp_err_t espnow_link_send_hello(void);
esp_err_t espnow_link_add_peer(const uint8_t mac[APP_MAC_LEN]);
esp_err_t espnow_link_remove_peer(const uint8_t mac[APP_MAC_LEN]);
bool espnow_link_peer_exists(const uint8_t mac[APP_MAC_LEN]);
int espnow_link_get_peer_count(void);
int espnow_link_get_encrypted_peer_count(void);
size_t espnow_link_get_neighbors(espnow_neighbor_t *out, size_t max_neighbors);
bool espnow_link_find_neighbor_by_id(uint8_t node_id, espnow_neighbor_t *out);
void espnow_link_prune_neighbors(uint32_t timeout_ms);
esp_err_t espnow_link_send(const uint8_t mac[APP_MAC_LEN], const void *data, size_t len);
esp_err_t espnow_link_send_to_id(uint8_t node_id, const void *data, size_t len);
esp_err_t espnow_link_send_broadcast(const void *data, size_t len);
bool espnow_link_receive(espnow_rx_item_t *item, TickType_t timeout);
void espnow_link_get_sta_mac(uint8_t mac[APP_MAC_LEN]);
void espnow_link_get_ap_mac(uint8_t mac[APP_MAC_LEN]);
uint8_t espnow_link_get_channel(void);
int espnow_link_get_ap_client_count(void);
esp_err_t espnow_link_get_ap_ip(char *out, size_t out_len);
void espnow_link_get_stats(espnow_link_stats_t *stats);
const uint8_t *espnow_link_broadcast_mac(void);

#ifdef __cplusplus
}
#endif
