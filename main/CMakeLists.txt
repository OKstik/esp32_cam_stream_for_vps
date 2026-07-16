idf_component_register(SRCS "main.c" "camera.c" "wifi_streaming.c"
        INCLUDE_DIRS "."
        REQUIRES esp32-camera nvs_flash esp_wifi esp_netif lwip esp_http_server)