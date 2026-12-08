#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Mounts the /www SPIFFS partition and starts the HTTP + WebSocket server.
 */
esp_err_t web_server_start(void);

/**
 * @brief Stops the HTTP + WebSocket server and unmounts /www if mounted.
 */
esp_err_t web_server_stop(void);

#ifdef __cplusplus
}
#endif
