#include "espnow_link.h"

#include "sdkconfig.h"
#include "esp_event.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define WIFI_AP_STARTED_BIT BIT0
#define WIFI_STA_STARTED_BIT BIT1

static const char *TAG = "espnow_link";
static const uint8_t s_broadcast[APP_MAC_LEN] = {0xFF, 0xFF, 0xFF,
                                                 0xFF, 0xFF, 0xFF};

static QueueHandle_t s_rx_queue = NULL;
static QueueHandle_t s_discovery_queue = NULL;
static SemaphoreHandle_t s_neighbor_mutex = NULL;
static EventGroupHandle_t s_wifi_events = NULL;
static esp_netif_t *s_ap_netif = NULL;
static esp_netif_t *s_sta_netif = NULL;
static esp_event_handler_instance_t s_wifi_evt_inst = NULL;
static esp_event_handler_instance_t s_ip_evt_inst = NULL;
static TaskHandle_t s_dns_task = NULL;
static TaskHandle_t s_discovery_task = NULL;
static volatile bool s_dns_running = false;
static volatile bool s_discovery_running = false;
static int s_dns_sock = -1;

static bool s_initialized = false;
/* Set only after esp_now_init() + both register_*_cb() succeed.
 * Guards deinit so we never call esp_now_unregister_* / esp_now_deinit()
 * before ESP-NOW is actually running (avoids tcpip_send_msg_wait_sem crash). */
static bool s_espnow_initialized = false;
static uint8_t s_sta_mac[APP_MAC_LEN];
static uint8_t s_ap_mac[APP_MAC_LEN];
static uint8_t s_channel = 6;
static uint8_t s_pmk[ESP_NOW_KEY_LEN];
static uint8_t s_lmk[ESP_NOW_KEY_LEN];

#ifdef CONFIG_APP_NODE_ID
static uint8_t s_node_id = CONFIG_APP_NODE_ID;
#else
static uint8_t s_node_id = 1;
#endif

#ifdef CONFIG_APP_NODE_NAME
static char s_node_name[16] = CONFIG_APP_NODE_NAME;
#else
static char s_node_name[16] = "NODE";
#endif

static uint16_t s_hello_seq = 1;
static espnow_neighbor_t s_neighbors[ESPNOW_MAX_NEIGHBORS] = {};

static uint32_t s_tx_sent = 0;
static uint32_t s_tx_callbacks = 0;
static uint32_t s_tx_ok = 0;
static uint32_t s_tx_fail = 0;
static uint32_t s_rx_received = 0;
static uint32_t s_rx_dropped = 0;
static uint32_t s_rx_invalid = 0;

static uint32_t radio_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool parse_hex_nibble(char c, uint8_t *out) {
  if (!out) return false;
  if (c >= '0' && c <= '9') {
    *out = (uint8_t)(c - '0');
    return true;
  }
  c = (char)tolower((unsigned char)c);
  if (c >= 'a' && c <= 'f') {
    *out = (uint8_t)(c - 'a' + 10);
    return true;
  }
  return false;
}

static bool load_espnow_keys(void) {
  const char *hex = CONFIG_APP_ESPNOW_KEY_HEX;
  uint8_t key[ESP_NOW_KEY_LEN * 2] = {};
  if (strlen(hex) != sizeof(key) * 2) {
    ESP_LOGE(TAG, "APP_ESPNOW_KEY_HEX must contain exactly 64 hex characters");
    return false;
  }
  for (size_t i = 0; i < sizeof(key); ++i) {
    uint8_t hi = 0, lo = 0;
    if (!parse_hex_nibble(hex[i * 2], &hi) ||
        !parse_hex_nibble(hex[i * 2 + 1], &lo)) {
      ESP_LOGE(TAG, "APP_ESPNOW_KEY_HEX contains a non-hex character");
      return false;
    }
    key[i] = (uint8_t)((hi << 4) | lo);
  }
  memcpy(s_pmk, key, sizeof(s_pmk));
  memcpy(s_lmk, key + sizeof(s_pmk), sizeof(s_lmk));
  memset(key, 0, sizeof(key));
  return true;
}

static void recv_cb(const esp_now_recv_info_t *info, const uint8_t *data,
                    int len) {
  if (!info || !info->src_addr || !data || len <= 0 ||
      len > (int)APP_ESPNOW_FRAME_MAX || !s_rx_queue) {
    __atomic_fetch_add(&s_rx_dropped, 1u, __ATOMIC_RELAXED);
    return;
  }
  espnow_rx_item_t item = {};
  memcpy(item.src_mac, info->src_addr, APP_MAC_LEN);
  item.len = (uint16_t)len;
  memcpy(item.data, data, (size_t)len);
  if (info->rx_ctrl) {
    item.rssi = (int8_t)info->rx_ctrl->rssi;
  }
  if (s_discovery_queue) {
    (void)xQueueSend(s_discovery_queue, &item, 0);
  }
  if (xQueueSend(s_rx_queue, &item, 0) == pdTRUE) {
    __atomic_fetch_add(&s_rx_received, 1u, __ATOMIC_RELAXED);
  } else {
    __atomic_fetch_add(&s_rx_dropped, 1u, __ATOMIC_RELAXED);
  }
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
static void send_cb(const esp_now_send_info_t *tx_info,
                    esp_now_send_status_t status) {
  __atomic_fetch_add(&s_tx_callbacks, 1u, __ATOMIC_RELAXED);
  const bool ok = (status == ESP_NOW_SEND_SUCCESS) &&
                  (!tx_info || tx_info->tx_status == WIFI_SEND_SUCCESS);
  if (ok) {
    __atomic_fetch_add(&s_tx_ok, 1u, __ATOMIC_RELAXED);
    return;
  }
  __atomic_fetch_add(&s_tx_fail, 1u, __ATOMIC_RELAXED);
  if (tx_info && tx_info->des_addr) {
    ESP_LOGD(TAG, "MAC-layer send failure to " MACSTR,
             MAC2STR(tx_info->des_addr));
  } else {
    ESP_LOGD(TAG, "MAC-layer send failure");
  }
}
#else
static void send_cb(const uint8_t *mac_addr, esp_now_send_status_t status) {
  (void)mac_addr;
  __atomic_fetch_add(&s_tx_callbacks, 1u, __ATOMIC_RELAXED);
  if (status == ESP_NOW_SEND_SUCCESS) {
    __atomic_fetch_add(&s_tx_ok, 1u, __ATOMIC_RELAXED);
  } else {
    __atomic_fetch_add(&s_tx_fail, 1u, __ATOMIC_RELAXED);
    ESP_LOGD(TAG, "MAC-layer send failure");
  }
}
#endif

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
  (void)arg;
  if (event_base == WIFI_EVENT) {
    switch (event_id) {
    case WIFI_EVENT_AP_START:
      if (s_wifi_events) {
        xEventGroupSetBits(s_wifi_events, WIFI_AP_STARTED_BIT);
      }
      ESP_LOGI(TAG, "SoftAP started");
      break;
    case WIFI_EVENT_STA_START:
      if (s_wifi_events) {
        xEventGroupSetBits(s_wifi_events, WIFI_STA_STARTED_BIT);
      }
      break;
    case WIFI_EVENT_AP_STOP:
      if (s_wifi_events) {
        xEventGroupClearBits(s_wifi_events, WIFI_AP_STARTED_BIT);
      }
      ESP_LOGW(TAG, "SoftAP stopped");
      break;
    case WIFI_EVENT_AP_STACONNECTED: {
      const auto *evt = (const wifi_event_ap_staconnected_t *)event_data;
      if (evt) {
        ESP_LOGI(TAG, "Phone/STA joined SoftAP: " MACSTR ", AID=%u",
                 MAC2STR(evt->mac), evt->aid);
      }
      break;
    }
    case WIFI_EVENT_AP_STADISCONNECTED: {
      const auto *evt = (const wifi_event_ap_stadisconnected_t *)event_data;
      if (evt) {
        ESP_LOGI(TAG, "Phone/STA left SoftAP: " MACSTR ", AID=%u, reason=%u",
                 MAC2STR(evt->mac), evt->aid, evt->reason);
      }
      break;
    }
    default:
      break;
    }
  } else if (event_base == IP_EVENT && event_id == IP_EVENT_AP_STAIPASSIGNED) {
    const auto *evt = (const ip_event_ap_staipassigned_t *)event_data;
    if (evt) {
      ESP_LOGI(TAG, "SoftAP DHCP assigned IP " IPSTR " to " MACSTR,
               IP2STR(&evt->ip), MAC2STR(evt->mac));
    }
  }
}

/*
 * Lightweight Captive Portal DNS server (UDP/53).
 * Resolves A-record queries to 192.168.4.1 so mobile devices keep the
 * SoftAP association alive and pop up the local chat interface offline.
 */
static void captive_dns_task(void *arg) {
  (void)arg;
  const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock < 0) {
    ESP_LOGW(TAG, "Captive DNS socket creation failed");
    s_dns_task = NULL;
    vTaskDelete(NULL);
    return;
  }

  struct timeval tv = {};
  tv.tv_sec = 0;
  tv.tv_usec = 500000;
  (void)setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  struct sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(53);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);

  if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    ESP_LOGW(TAG, "Captive DNS bind failed");
    close(sock);
    s_dns_task = NULL;
    vTaskDelete(NULL);
    return;
  }

  s_dns_sock = sock;
  uint8_t buf[512];
  char ap_ip_str[16] = "192.168.4.1";
  (void)espnow_link_get_ap_ip(ap_ip_str, sizeof(ap_ip_str));
  const uint32_t ap_ip = inet_addr(ap_ip_str);

  while (s_dns_running) {
    struct sockaddr_in client = {};
    socklen_t client_len = sizeof(client);
    const int rx_len = recvfrom(sock, buf, sizeof(buf), 0,
                                (struct sockaddr *)&client, &client_len);
    if (rx_len < 12 || rx_len > (int)(sizeof(buf) - 16)) {
      continue;
    }

    const uint16_t qdcount = (uint16_t)((buf[4] << 8) | buf[5]);
    if (qdcount == 0) {
      continue;
    }

    // Walk QNAME safely to find end of question section
    int pos = 12;
    while (pos < rx_len && buf[pos] != 0) {
      const uint8_t label_len = buf[pos];
      if ((label_len & 0xC0u) != 0) {
        pos += 2;
        break;
      }
      pos += 1 + label_len;
    }
    if (pos < rx_len && buf[pos] == 0) {
      pos += 1;
    }
    if (pos + 4 > rx_len) {
      continue;
    }

    const uint16_t qtype = (uint16_t)((buf[pos] << 8) | buf[pos + 1]);
    const int q_end = pos + 4;

    // Build DNS response in-place
    buf[2] = 0x81; // QR=1, RD=1
    buf[3] = 0x80; // RA=1, RCODE=0
    buf[6] = 0x00;
    buf[7] =
        (qtype == 1) ? 0x01 : 0x00; // Answer count: 1 for A-record, 0 otherwise
    buf[8] = 0x00;
    buf[9] = 0x00;
    buf[10] = 0x00;
    buf[11] = 0x00;

    int tx_len = q_end;
    if (qtype == 1 && q_end + 16 <= (int)sizeof(buf)) {
      uint8_t *ans = buf + q_end;
      ans[0] = 0xC0;
      ans[1] = 0x0C; // Pointer to QNAME at offset 12
      ans[2] = 0x00;
      ans[3] = 0x01; // TYPE A
      ans[4] = 0x00;
      ans[5] = 0x01; // CLASS IN
      ans[6] = 0x00;
      ans[7] = 0x00;
      ans[8] = 0x00;
      ans[9] = 60; // TTL 60s
      ans[10] = 0x00;
      ans[11] = 0x04; // RDLENGTH 4
      memcpy(ans + 12, &ap_ip, 4);
      tx_len += 16;
    }

    (void)sendto(sock, buf, (size_t)tx_len, 0, (struct sockaddr *)&client,
                 client_len);
  }

  s_dns_sock = -1;
  close(sock);
  s_dns_task = NULL;
  vTaskDelete(NULL);
}

static esp_err_t configure_ap_netif_and_dhcp(void) {
  if (!s_ap_netif) {
    return ESP_ERR_INVALID_STATE;
  }

  /* Stop DHCP server unconditionally before changing IP info.
   * esp_netif_set_ip_info() returns ESP_ERR_ESP_NETIF_DHCP_NOT_STOPPED
   * if the server is in any active state; ignore ALREADY_STOPPED. */
  esp_err_t stop_err = esp_netif_dhcps_stop(s_ap_netif);
  if (stop_err != ESP_OK && stop_err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
    ESP_LOGW(TAG, "dhcps_stop unexpected error: %s", esp_err_to_name(stop_err));
  }

#if defined(CONFIG_APP_NODE_ID) && (CONFIG_APP_NODE_ID == 1)
  const uint8_t third_octet = 4;
#else
  const uint8_t third_octet = 5;
#endif
  esp_netif_ip_info_t ip_info = {};
  esp_netif_set_ip4_addr(&ip_info.ip, 192, 168, third_octet, 1);
  esp_netif_set_ip4_addr(&ip_info.gw, 192, 168, third_octet, 1);
  esp_netif_set_ip4_addr(&ip_info.netmask, 255, 255, 255, 0);
  esp_err_t err = esp_netif_set_ip_info(s_ap_netif, &ip_info);
  if (err != ESP_OK) {
    return err;
  }

  uint8_t dhcps_dns = 1;
  (void)esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                               ESP_NETIF_DOMAIN_NAME_SERVER, &dhcps_dns,
                               sizeof(dhcps_dns));

  esp_netif_dns_info_t dns_info = {};
  dns_info.ip.type = ESP_IPADDR_TYPE_V4;
  dns_info.ip.u_addr.ip4 = ip_info.ip;
  (void)esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns_info);

  /* Restart DHCP server with the new IP config. */
  err = esp_netif_dhcps_start(s_ap_netif);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "dhcps_start failed: %s", esp_err_to_name(err));
  }

  return ESP_OK;
}

static void upsert_neighbor(const uint8_t mac[APP_MAC_LEN], uint8_t node_id,
                            int8_t rssi, const char *opt_name) {
  if (!mac || node_id == 0 || !s_neighbor_mutex) {
    return;
  }

  const uint32_t now_ms = radio_now_ms();
  bool is_new = false;
  bool came_online = false;
  char display_name[16] = {};

  xSemaphoreTake(s_neighbor_mutex, portMAX_DELAY);
  espnow_neighbor_t *slot = NULL;
  espnow_neighbor_t *free_slot = NULL;
  for (size_t i = 0; i < ESPNOW_MAX_NEIGHBORS; ++i) {
    if (s_neighbors[i].used &&
        memcmp(s_neighbors[i].mac, mac, APP_MAC_LEN) == 0) {
      slot = &s_neighbors[i];
      break;
    }
    if (!s_neighbors[i].used && !free_slot) {
      free_slot = &s_neighbors[i];
    }
  }

  if (slot) {
    came_online = !slot->online;
    slot->node_id = node_id;
    slot->rssi = rssi;
    slot->last_seen_ms = now_ms;
    slot->online = true;
    if (opt_name && opt_name[0]) {
      snprintf(slot->name, sizeof(slot->name), "%s", opt_name);
    }
    snprintf(display_name, sizeof(display_name), "%s", slot->name);
  } else if (free_slot) {
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->used = true;
    free_slot->online = true;
    free_slot->node_id = node_id;
    memcpy(free_slot->mac, mac, APP_MAC_LEN);
    free_slot->rssi = rssi;
    free_slot->last_seen_ms = now_ms;
    if (opt_name && opt_name[0]) {
      snprintf(free_slot->name, sizeof(free_slot->name), "%s", opt_name);
    } else {
      snprintf(free_slot->name, sizeof(free_slot->name), "NODE_%u", node_id);
    }
    snprintf(display_name, sizeof(display_name), "%s", free_slot->name);
    is_new = true;
  }
  xSemaphoreGive(s_neighbor_mutex);

  if (is_new || came_online) {
    ESP_LOGI(TAG, "[PEER] %s %s (id=%u, rssi=%d, mac=" MACSTR ")",
             is_new ? "discovered" : "online", display_name, node_id, rssi,
             MAC2STR(mac));
  }
}

static void process_discovery_frame(const espnow_rx_item_t *item) {
  if (!item || item->len == 0 || item->len > APP_ESPNOW_FRAME_MAX) {
    return;
  }
  app_packet_view_t pkt = {};
  if (app_packet_decode(item->data, item->len, &pkt) != ESP_OK) {
    __atomic_fetch_add(&s_rx_invalid, 1u, __ATOMIC_RELAXED);
    return;
  }
  if (pkt.header.sender_id == 0 || pkt.header.sender_id == s_node_id) {
    return;
  }

  if (!espnow_link_peer_exists(item->src_mac)) {
    const esp_err_t err = espnow_link_add_peer(item->src_mac);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "Auto esp_now_add_peer failed for " MACSTR " (%s)",
               MAC2STR(item->src_mac), esp_err_to_name(err));
    }
  }

  char name[16] = {};
  if (pkt.header.type == MSG_TYPE_HELLO &&
      pkt.header.payload_length == sizeof(app_hello_payload_t)) {
    app_hello_payload_t hello = {};
    memcpy(&hello, pkt.payload, sizeof(hello));
    hello.name[sizeof(hello.name) - 1] = '\0';
    snprintf(name, sizeof(name), "%s", hello.name);
  }

  upsert_neighbor(item->src_mac, pkt.header.sender_id, item->rssi,
                  name[0] ? name : NULL);
}

static void peer_discovery_task(void *arg) {
  (void)arg;
  uint32_t last_hello_ms = 0;
  uint32_t last_prune_ms = radio_now_ms();

  while (s_discovery_running) {
    const uint32_t now_ms = radio_now_ms();
    if (last_hello_ms == 0 ||
        (uint32_t)(now_ms - last_hello_ms) >= ESPNOW_HELLO_PERIOD_MS) {
      (void)espnow_link_send_hello();
      last_hello_ms = now_ms;
    }

    if ((uint32_t)(now_ms - last_prune_ms) >= ESPNOW_PRUNE_PERIOD_MS) {
      espnow_link_prune_neighbors(ESPNOW_NEIGHBOR_TIMEOUT_MS);
      last_prune_ms = now_ms;
    }

    espnow_rx_item_t item = {};
    if (s_discovery_queue &&
        xQueueReceive(s_discovery_queue, &item, pdMS_TO_TICKS(200)) == pdTRUE) {
      process_discovery_frame(&item);
    }
  }

  s_discovery_task = NULL;
  vTaskDelete(NULL);
}

void espnow_link_set_node_info(uint8_t node_id, const char *node_name) {
  if (node_id != 0) {
    s_node_id = node_id;
  }
  if (node_name && node_name[0]) {
    snprintf(s_node_name, sizeof(s_node_name), "%s", node_name);
  }
}

esp_err_t espnow_link_send_hello(void) {
  app_hello_payload_t hello = {};
  snprintf(hello.name, sizeof(hello.name), "%s", s_node_name);
  hello.channel = espnow_link_get_channel();

  uint8_t frame[APP_ESPNOW_FRAME_MAX];
  size_t frame_len = 0;
  uint16_t seq = s_hello_seq++;
  if (s_hello_seq == 0) {
    s_hello_seq = 1;
  }
  const uint32_t msg_id = 0xD15C0000u | (uint32_t)seq;

  const esp_err_t err = app_packet_encode(
      MSG_TYPE_HELLO, msg_id, seq, s_node_id, 0, radio_now_ms(), &hello,
      sizeof(hello), frame, sizeof(frame), &frame_len);
  if (err != ESP_OK) {
    return err;
  }
  if (frame_len > APP_ESPNOW_FRAME_MAX) {
    return ESP_ERR_INVALID_SIZE;
  }
  return espnow_link_send_broadcast(frame, frame_len);
}

size_t espnow_link_get_neighbors(espnow_neighbor_t *out, size_t max_neighbors) {
  if (!out || max_neighbors == 0 || !s_neighbor_mutex) {
    return 0;
  }
  size_t count = 0;
  const uint32_t now_ms = radio_now_ms();
  xSemaphoreTake(s_neighbor_mutex, portMAX_DELAY);
  for (size_t i = 0; i < ESPNOW_MAX_NEIGHBORS && count < max_neighbors; ++i) {
    if (s_neighbors[i].used) {
      out[count] = s_neighbors[i];
      out[count].age_ms = (uint32_t)(now_ms - s_neighbors[i].last_seen_ms);
      count++;
    }
  }
  xSemaphoreGive(s_neighbor_mutex);
  return count;
}

bool espnow_link_find_neighbor_by_id(uint8_t node_id, espnow_neighbor_t *out) {
  if (node_id == 0 || !s_neighbor_mutex) {
    return false;
  }
  bool found = false;
  const uint32_t now_ms = radio_now_ms();
  xSemaphoreTake(s_neighbor_mutex, portMAX_DELAY);
  for (size_t i = 0; i < ESPNOW_MAX_NEIGHBORS; ++i) {
    if (s_neighbors[i].used && s_neighbors[i].node_id == node_id) {
      if (out) {
        *out = s_neighbors[i];
        out->age_ms = (uint32_t)(now_ms - s_neighbors[i].last_seen_ms);
      }
      found = true;
      break;
    }
  }
  xSemaphoreGive(s_neighbor_mutex);
  return found;
}

void espnow_link_prune_neighbors(uint32_t timeout_ms) {
  if (!s_neighbor_mutex) {
    return;
  }

  typedef struct {
    uint8_t mac[APP_MAC_LEN];
    uint8_t node_id;
    char name[16];
  } expired_neighbor_t;

  expired_neighbor_t expired[ESPNOW_MAX_NEIGHBORS] = {};
  size_t expired_count = 0;
  const uint32_t now_ms = radio_now_ms();

  xSemaphoreTake(s_neighbor_mutex, portMAX_DELAY);
  for (size_t i = 0; i < ESPNOW_MAX_NEIGHBORS; ++i) {
    if (s_neighbors[i].used && s_neighbors[i].online &&
        (uint32_t)(now_ms - s_neighbors[i].last_seen_ms) >= timeout_ms) {
      s_neighbors[i].online = false;
      if (expired_count < ESPNOW_MAX_NEIGHBORS) {
        memcpy(expired[expired_count].mac, s_neighbors[i].mac, APP_MAC_LEN);
        expired[expired_count].node_id = s_neighbors[i].node_id;
        snprintf(expired[expired_count].name,
                 sizeof(expired[expired_count].name), "%s", s_neighbors[i].name);
        expired_count++;
      }
    }
  }
  xSemaphoreGive(s_neighbor_mutex);

  for (size_t i = 0; i < expired_count; ++i) {
    ESP_LOGW(TAG, "[PEER] timeout %s (id=%u, mac=" MACSTR ")",
             expired[i].name, expired[i].node_id, MAC2STR(expired[i].mac));
    if (memcmp(expired[i].mac, s_broadcast, APP_MAC_LEN) != 0 &&
        esp_now_is_peer_exist(expired[i].mac)) {
      const esp_err_t err = esp_now_del_peer(expired[i].mac);
      if (err != ESP_OK && err != ESP_ERR_ESPNOW_NOT_FOUND) {
        ESP_LOGW(TAG, "[PEER] esp_now_del_peer failed for " MACSTR " (%s)",
                 MAC2STR(expired[i].mac), esp_err_to_name(err));
      }
    }
  }
}

esp_err_t espnow_link_add_peer(const uint8_t mac[APP_MAC_LEN]) {
  if (!mac) {
    return ESP_ERR_INVALID_ARG;
  }
  if (esp_now_is_peer_exist(mac)) {
    return ESP_OK;
  }

  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, APP_MAC_LEN);
  peer.channel = s_channel;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = memcmp(mac, s_broadcast, APP_MAC_LEN) != 0;
  if (peer.encrypt) {
    memcpy(peer.lmk, s_lmk, sizeof(peer.lmk));
  }

  esp_err_t err = esp_now_add_peer(&peer);
  if (err == ESP_ERR_ESPNOW_FULL) {
    esp_now_peer_info_t victim = {};
    if (esp_now_fetch_peer(true, &victim) == ESP_OK &&
        memcmp(victim.peer_addr, s_broadcast, APP_MAC_LEN) != 0) {
      ESP_LOGW(TAG, "Peer table full; evicting " MACSTR,
               MAC2STR(victim.peer_addr));
      (void)esp_now_del_peer(victim.peer_addr);
      err = esp_now_add_peer(&peer);
    }
  }
  if (err == ESP_ERR_ESPNOW_EXIST) {
    return ESP_OK;
  }
  if (err == ESP_OK && peer.encrypt) {
    ESP_LOGI(TAG, "Added CCMP-encrypted peer " MACSTR, MAC2STR(mac));
  }
  return err;
}

esp_err_t espnow_link_remove_peer(const uint8_t mac[APP_MAC_LEN]) {
  if (!mac || memcmp(mac, s_broadcast, APP_MAC_LEN) == 0) {
    return ESP_ERR_INVALID_ARG;
  }
  return esp_now_del_peer(mac);
}

bool espnow_link_peer_exists(const uint8_t mac[APP_MAC_LEN]) {
  return mac && esp_now_is_peer_exist(mac);
}

int espnow_link_get_peer_count(void) {
  esp_now_peer_num_t num = {};
  if (esp_now_get_peer_num(&num) != ESP_OK) {
    return 0;
  }
  return num.total_num;
}

int espnow_link_get_encrypted_peer_count(void) {
  esp_now_peer_num_t num = {};
  if (esp_now_get_peer_num(&num) != ESP_OK) {
    return 0;
  }
  return num.encrypt_num;
}

esp_err_t espnow_link_init(uint8_t channel, const char *ap_ssid,
                           const char *ap_password) {
  if (s_initialized) {
    return ESP_OK;
  }
  if (channel < 1 || channel > 13) {
    ESP_LOGE(TAG, "Invalid Wi-Fi channel %u (expected 1..13)", channel);
    return ESP_ERR_INVALID_ARG;
  }

  s_channel = channel;
  if (!load_espnow_keys()) {
    return ESP_ERR_INVALID_ARG;
  }
  memset(s_neighbors, 0, sizeof(s_neighbors));
  __atomic_store_n(&s_tx_sent, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&s_tx_callbacks, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&s_tx_ok, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&s_tx_fail, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&s_rx_received, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&s_rx_dropped, 0u, __ATOMIC_RELAXED);
  __atomic_store_n(&s_rx_invalid, 0u, __ATOMIC_RELAXED);

  s_rx_queue = xQueueCreate(32, sizeof(espnow_rx_item_t));
  s_discovery_queue = xQueueCreate(16, sizeof(espnow_rx_item_t));
  s_neighbor_mutex = xSemaphoreCreateMutex();
  s_wifi_events = xEventGroupCreate();
  if (!s_rx_queue || !s_discovery_queue || !s_neighbor_mutex ||
      !s_wifi_events) {
    (void)espnow_link_deinit();
    return ESP_ERR_NO_MEM;
  }

  esp_err_t err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    (void)espnow_link_deinit();
    return err;
  }

  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    (void)espnow_link_deinit();
    return err;
  }

  if (!s_ap_netif) {
    s_ap_netif = esp_netif_create_default_wifi_ap();
  }
  if (!s_sta_netif) {
    s_sta_netif = esp_netif_create_default_wifi_sta();
  }
  if (!s_ap_netif || !s_sta_netif) {
    (void)espnow_link_deinit();
    return ESP_FAIL;
  }

  err = configure_ap_netif_and_dhcp();
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                            &wifi_event_handler, NULL,
                                            &s_wifi_evt_inst);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_AP_STAIPASSIGNED,
                                            &wifi_event_handler, NULL,
                                            &s_ip_evt_inst);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  err = esp_wifi_init(&cfg);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }
  err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }
  err = esp_wifi_set_mode(WIFI_MODE_APSTA);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  wifi_config_t ap_cfg = {};
  const char *ssid = (ap_ssid && ap_ssid[0]) ? ap_ssid : "APD-Node";
  const size_t ssid_len = strnlen(ssid, sizeof(ap_cfg.ap.ssid) - 1);
  memcpy(ap_cfg.ap.ssid, ssid, ssid_len);
  ap_cfg.ap.ssid[ssid_len] = '\0';
  ap_cfg.ap.ssid_len = (uint8_t)ssid_len;
  ap_cfg.ap.channel = channel;
  ap_cfg.ap.ssid_hidden = 0;
  ap_cfg.ap.max_connection = 4;
  ap_cfg.ap.beacon_interval = 100;
  ap_cfg.ap.dtim_period = 1;
  ap_cfg.ap.pmf_cfg.capable = true;
  ap_cfg.ap.pmf_cfg.required = false;

  if (ap_password && strlen(ap_password) >= 8) {
    const size_t pass_len = strnlen(ap_password, sizeof(ap_cfg.ap.password) - 1);
    memcpy(ap_cfg.ap.password, ap_password, pass_len);
    ap_cfg.ap.password[pass_len] = '\0';
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_cfg.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
  } else {
    if (ap_password && ap_password[0] != '\0') {
      ESP_LOGW(TAG,
               "SoftAP password shorter than 8 chars; falling back to OPEN");
    }
    ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    ap_cfg.ap.pairwise_cipher = WIFI_CIPHER_TYPE_NONE;
  }

  err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  // Keep STA idle on RAM config so it never triggers background scans/channel hops
  wifi_config_t sta_cfg = {};
  err = esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  const uint8_t proto =
      WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
  (void)esp_wifi_set_protocol(WIFI_IF_AP, proto);
  (void)esp_wifi_set_protocol(WIFI_IF_STA, proto);
  (void)esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20);
  (void)esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW20);

  err = esp_wifi_start();
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  const EventBits_t started = xEventGroupWaitBits(
      s_wifi_events, WIFI_AP_STARTED_BIT | WIFI_STA_STARTED_BIT, pdFALSE,
      pdTRUE, pdMS_TO_TICKS(5000));
  if ((started & (WIFI_AP_STARTED_BIT | WIFI_STA_STARTED_BIT)) !=
      (WIFI_AP_STARTED_BIT | WIFI_STA_STARTED_BIT)) {
    ESP_LOGW(TAG, "Timed out waiting for AP+STA start bits (0x%lx)",
             (unsigned long)started);
  }

  // Disable Wi-Fi power save so ESP-NOW RTT stays consistently low (< 50ms)
  err = esp_wifi_set_ps(WIFI_PS_NONE);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }
  err = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  err = esp_wifi_get_mac(WIFI_IF_STA, s_sta_mac);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }
  err = esp_wifi_get_mac(WIFI_IF_AP, s_ap_mac);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  err = esp_now_init();
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }
  err = esp_now_register_recv_cb(recv_cb);
  if (err != ESP_OK) {
    (void)esp_now_deinit(); /* safe: esp_now_init() succeeded */
    (void)espnow_link_deinit();
    return err;
  }
  err = esp_now_register_send_cb(send_cb);
  if (err != ESP_OK) {
    (void)esp_now_unregister_recv_cb();
    (void)esp_now_deinit();
    (void)espnow_link_deinit();
    return err;
  }
  /* Mark ESP-NOW as fully initialised BEFORE any further deinit path
   * so that espnow_link_deinit() can safely call unregister/deinit. */
  s_espnow_initialized = true;
  err = esp_now_set_pmk(s_pmk);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to configure ESP-NOW PMK: %s", esp_err_to_name(err));
    (void)espnow_link_deinit();
    return err;
  }
  ESP_LOGI(TAG, "ESP-NOW CCMP encryption enabled for unicast peers");
  err = espnow_link_add_peer(s_broadcast);
  if (err != ESP_OK) {
    (void)espnow_link_deinit();
    return err;
  }

  if (!s_dns_task) {
    s_dns_running = true;
    if (xTaskCreate(captive_dns_task, "captive_dns", 3072, NULL, 3,
                    &s_dns_task) != pdPASS) {
      s_dns_running = false;
      s_dns_task = NULL;
      ESP_LOGW(TAG, "Failed to start captive DNS task");
    }
  }

  if (!s_discovery_task) {
    s_discovery_running = true;
    if (xTaskCreate(peer_discovery_task, "peer_discovery", 4096, NULL, 4,
                    &s_discovery_task) != pdPASS) {
      s_discovery_running = false;
      s_discovery_task = NULL;
      ESP_LOGW(TAG, "Failed to start peer discovery task");
    }
  }

  uint8_t actual_ch = channel;
  wifi_second_chan_t actual_sec = WIFI_SECOND_CHAN_NONE;
  (void)esp_wifi_get_channel(&actual_ch, &actual_sec);

  char ap_ip_str[16] = "192.168.4.1";
  (void)espnow_link_get_ap_ip(ap_ip_str, sizeof(ap_ip_str));

  s_initialized = true;
  ESP_LOGI(TAG,
           "SoftAP '%s' (%s, %s) + ESP-NOW ready on ch %u | STA MAC " MACSTR
           " | AP MAC " MACSTR,
           (const char *)ap_cfg.ap.ssid, ap_ip_str,
           ap_cfg.ap.authmode == WIFI_AUTH_OPEN ? "OPEN" : "WPA2-PSK",
           actual_ch, MAC2STR(s_sta_mac), MAC2STR(s_ap_mac));
  return ESP_OK;
}

esp_err_t espnow_link_deinit(void) {
  s_discovery_running = false;
  for (int i = 0; i < 20 && s_discovery_task != NULL; ++i) {
    vTaskDelay(pdMS_TO_TICKS(50));
  }

  s_dns_running = false;
  if (s_dns_sock >= 0) {
    close(s_dns_sock);
    s_dns_sock = -1;
  }
  for (int i = 0; i < 20 && s_dns_task != NULL; ++i) {
    vTaskDelay(pdMS_TO_TICKS(50));
  }

  /* Only call ESP-NOW de-init APIs if ESP-NOW was fully started.
   * Calling esp_now_unregister_send_cb() before esp_now_init() completes
   * causes a crash in tcpip_send_msg_wait_sem (tcpip.c:453). */
  if (s_espnow_initialized) {
    (void)esp_now_unregister_send_cb();
    (void)esp_now_unregister_recv_cb();
    (void)esp_now_deinit();
    s_espnow_initialized = false;
  }

  if (s_wifi_evt_inst) {
    (void)esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                s_wifi_evt_inst);
    s_wifi_evt_inst = NULL;
  }
  if (s_ip_evt_inst) {
    (void)esp_event_handler_instance_unregister(
        IP_EVENT, IP_EVENT_AP_STAIPASSIGNED, s_ip_evt_inst);
    s_ip_evt_inst = NULL;
  }

  (void)esp_wifi_stop();
  (void)esp_wifi_deinit();

  if (s_rx_queue) {
    vQueueDelete(s_rx_queue);
    s_rx_queue = NULL;
  }
  if (s_discovery_queue) {
    vQueueDelete(s_discovery_queue);
    s_discovery_queue = NULL;
  }
  if (s_neighbor_mutex) {
    vSemaphoreDelete(s_neighbor_mutex);
    s_neighbor_mutex = NULL;
  }
  if (s_wifi_events) {
    vEventGroupDelete(s_wifi_events);
    s_wifi_events = NULL;
  }

  s_initialized = false;
  return ESP_OK;
}

esp_err_t espnow_link_send(const uint8_t mac[APP_MAC_LEN], const void *data,
                           size_t len) {
  if (!mac || !data || len == 0 || len > APP_ESPNOW_FRAME_MAX) {
    return ESP_ERR_INVALID_ARG;
  }
  const esp_err_t err = espnow_link_add_peer(mac);
  if (err != ESP_OK) {
    return err;
  }
  const esp_err_t send_err = esp_now_send(mac, (const uint8_t *)data, len);
  if (send_err == ESP_OK) {
    __atomic_fetch_add(&s_tx_sent, 1u, __ATOMIC_RELAXED);
  }
  return send_err;
}

esp_err_t espnow_link_send_to_id(uint8_t node_id, const void *data,
                                 size_t len) {
  if (node_id == 0 || !data || len == 0 || len > APP_ESPNOW_FRAME_MAX) {
    return ESP_ERR_INVALID_ARG;
  }
  if (!s_neighbor_mutex) {
    return ESP_ERR_INVALID_STATE;
  }

  uint8_t dst_mac[APP_MAC_LEN] = {};
  bool found = false;
  xSemaphoreTake(s_neighbor_mutex, portMAX_DELAY);
  for (size_t i = 0; i < ESPNOW_MAX_NEIGHBORS; ++i) {
    if (s_neighbors[i].used && s_neighbors[i].online &&
        s_neighbors[i].node_id == node_id) {
      memcpy(dst_mac, s_neighbors[i].mac, APP_MAC_LEN);
      found = true;
      break;
    }
  }
  xSemaphoreGive(s_neighbor_mutex);

  if (!found) {
    return ESP_ERR_NOT_FOUND;
  }
  return espnow_link_send(dst_mac, data, len);
}

esp_err_t espnow_link_send_broadcast(const void *data, size_t len) {
  return espnow_link_send(s_broadcast, data, len);
}

bool espnow_link_receive(espnow_rx_item_t *item, TickType_t timeout) {
  return item && s_rx_queue &&
         xQueueReceive(s_rx_queue, item, timeout) == pdTRUE;
}

void espnow_link_get_sta_mac(uint8_t mac[APP_MAC_LEN]) {
  if (mac) {
    memcpy(mac, s_sta_mac, APP_MAC_LEN);
  }
}

void espnow_link_get_ap_mac(uint8_t mac[APP_MAC_LEN]) {
  if (mac) {
    memcpy(mac, s_ap_mac, APP_MAC_LEN);
  }
}

uint8_t espnow_link_get_channel(void) {
  uint8_t ch = s_channel;
  wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
  if (s_initialized && esp_wifi_get_channel(&ch, &sec) == ESP_OK) {
    return ch;
  }
  return s_channel;
}

int espnow_link_get_ap_client_count(void) {
  wifi_sta_list_t sta_list = {};
  if (esp_wifi_ap_get_sta_list(&sta_list) != ESP_OK) {
    return 0;
  }
  return sta_list.num;
}

esp_err_t espnow_link_get_ap_ip(char *out, size_t out_len) {
  if (!out || out_len == 0) {
    return ESP_ERR_INVALID_ARG;
  }
  if (!s_ap_netif) {
    snprintf(out, out_len, "0.0.0.0");
    return ESP_ERR_INVALID_STATE;
  }
  esp_netif_ip_info_t ip_info = {};
  const esp_err_t err = esp_netif_get_ip_info(s_ap_netif, &ip_info);
  if (err != ESP_OK) {
    snprintf(out, out_len, "0.0.0.0");
    return err;
  }
  snprintf(out, out_len, IPSTR, IP2STR(&ip_info.ip));
  return ESP_OK;
}

void espnow_link_get_stats(espnow_link_stats_t *stats) {
  if (!stats) {
    return;
  }
  stats->tx_sent = __atomic_load_n(&s_tx_sent, __ATOMIC_RELAXED);
  stats->tx_callbacks = __atomic_load_n(&s_tx_callbacks, __ATOMIC_RELAXED);
  stats->tx_ok = __atomic_load_n(&s_tx_ok, __ATOMIC_RELAXED);
  stats->tx_fail = __atomic_load_n(&s_tx_fail, __ATOMIC_RELAXED);
  stats->rx_received = __atomic_load_n(&s_rx_received, __ATOMIC_RELAXED);
  stats->rx_dropped = __atomic_load_n(&s_rx_dropped, __ATOMIC_RELAXED);
  stats->rx_invalid = __atomic_load_n(&s_rx_invalid, __ATOMIC_RELAXED);
}

const uint8_t *espnow_link_broadcast_mac(void) { return s_broadcast; }
