#ifndef WIFI_STREAMING_H
#define WIFI_STREAMING_H

#include "esp_err.h"

#define WIFI_SSID      "KostyaAndMasha_2G1"
#define WIFI_PASSWORD  "yaShpakovskiy"
#define WIFI_MAXIMUM_RETRY  5

esp_err_t wifi_init_sta(void);
void start_video_stream_task(void);
esp_err_t get_wifi_status(void);

#endif // WIFI_STREAMING_H