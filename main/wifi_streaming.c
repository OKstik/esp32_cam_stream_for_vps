#include "wifi_streaming.h"
#include "camera.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_rom_sys.h"
#include <string.h>
#include <sys/socket.h>
#include <netdb.h>
#include <fcntl.h>
#include "esp_http_server.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "WIFI_UDP";

static EventGroupHandle_t s_wifi_event_group;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

#define UDP_SERVER_IP "2.26.68.112"
#define UDP_SERVER_PORT 3333
#define UDP_PAYLOAD_SIZE 1400

static const char* html_page =
    "<html><head><meta name='viewport' content='width=device-width, initial-scale=1'>"
    "<style>body{font-family:sans-serif; text-align:center; padding-top:50px; background:#f4f4f4;} "
    "input{margin:10px 0; padding:10px; width:80%; max-width:300px; border-radius:5px; border:1px solid #ccc;} "
    "input[type='submit']{background:#4ecdc4; color:white; font-weight:bold; cursor:pointer; border:none;}</style></head>"
    "<body><h2>Настройка Wi-Fi</h2>"
    "<form action='/save' method='POST'>"
    "<input type='text' name='ssid' placeholder='Название Wi-Fi сети (SSID)' required><br>"
    "<input type='password' name='pass' placeholder='Пароль от Wi-Fi' required><br>"
    "<input type='submit' value='Подключиться'></form></body></html>";

static esp_err_t root_get_handler(httpd_req_t *req) {
    httpd_resp_send(req, html_page, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t save_post_handler(httpd_req_t *req) {
    char buf[128] = {0};
    int ret, remaining = req->content_len;

    if (remaining >= sizeof(buf)) return ESP_FAIL;

    ret = httpd_req_recv(req, buf, remaining);
    if (ret <= 0) return ESP_FAIL;

    char ssid[32] = {0};
    char pass[64] = {0};

    httpd_query_key_value(buf, "ssid", ssid, sizeof(ssid));
    httpd_query_key_value(buf, "pass", pass, sizeof(pass));

    ESP_LOGI(TAG, "Получены новые данные! SSID: %s", ssid);

    nvs_handle_t nvs_handle;
    if (nvs_open("storage", NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, "wifi_ssid", ssid);
        nvs_set_str(nvs_handle, "wifi_pass", pass);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    const char* resp = "<html><body><h2>Сохранено!</h2><p>Очки перезагружаются и пробуют подключиться...</p></body></html>";
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);

    vTaskDelay(1000 / portTICK_PERIOD_MS);
    esp_restart();
    return ESP_OK;
}

esp_err_t captive_portal_handler(httpd_req_t *req, httpd_err_code_t error) {
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static void dns_server_task(void *pvParameters) {
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in server_addr = {
        .sin_family = AF_INET,
        .sin_port = htons(53),
        .sin_addr.s_addr = htonl(INADDR_ANY)
    };
    bind(sock, (struct sockaddr *)&server_addr, sizeof(server_addr));

    char rx_buffer[128];
    while (1) {
        struct sockaddr_in source_addr;
        socklen_t socklen = sizeof(source_addr);
        int len = recvfrom(sock, rx_buffer, sizeof(rx_buffer), 0, (struct sockaddr *)&source_addr, &socklen);

        if (len > 0 && len < 100) {
            rx_buffer[2] |= 0x80;
            rx_buffer[3] |= 0x80;
            rx_buffer[7] = 1;

            int ptr = len;
            rx_buffer[ptr++] = 0xc0; rx_buffer[ptr++] = 0x0c;
            rx_buffer[ptr++] = 0x00; rx_buffer[ptr++] = 0x01;
            rx_buffer[ptr++] = 0x00; rx_buffer[ptr++] = 0x01;
            rx_buffer[ptr++] = 0x00; rx_buffer[ptr++] = 0x00; rx_buffer[ptr++] = 0x00; rx_buffer[ptr++] = 0x3c;
            rx_buffer[ptr++] = 0x00; rx_buffer[ptr++] = 0x04;
            rx_buffer[ptr++] = 192; rx_buffer[ptr++] = 168; rx_buffer[ptr++] = 4; rx_buffer[ptr++] = 1;

            sendto(sock, rx_buffer, ptr, 0, (struct sockaddr *)&source_addr, sizeof(source_addr));
        }
    }
}

void start_ap_mode(void) {
    esp_netif_create_default_wifi_ap();
    wifi_config_t ap_config = {
        .ap = {
            .ssid = "ESP32-Glasses-Setup",
            .password = "",
            .max_connection = 4,
            .authmode = WIFI_AUTH_OPEN
        }
    };
    esp_wifi_set_mode(WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &ap_config);
    esp_wifi_start();

    xTaskCreate(&dns_server_task, "dns_server", 2048, NULL, 5, NULL);

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK) {
        httpd_uri_t uri_root = { .uri = "/", .method = HTTP_GET, .handler = root_get_handler, .user_ctx = NULL };
        httpd_uri_t uri_save = { .uri = "/save", .method = HTTP_POST, .handler = save_post_handler, .user_ctx = NULL };

        httpd_register_uri_handler(server, &uri_root);
        httpd_register_uri_handler(server, &uri_save);
        httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, captive_portal_handler);

        ESP_LOGI(TAG, "🌐 Режим AP запущен. Подключитесь к ESP32-Glasses-Setup");
    }
}

static int s_retry_num = 0;

static void event_handler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_num < WIFI_MAXIMUM_RETRY) {
            esp_wifi_connect(); s_retry_num++;
        } else xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_retry_num = 0; xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

esp_err_t wifi_init_sta(void) {
    s_wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    char ssid[32] = {0};
    char pass[64] = {0};
    nvs_handle_t nvs_handle;
    if (nvs_open("storage", NVS_READONLY, &nvs_handle) == ESP_OK) {
        size_t size = sizeof(ssid);
        nvs_get_str(nvs_handle, "wifi_ssid", ssid, &size);
        size = sizeof(pass);
        nvs_get_str(nvs_handle, "wifi_pass", pass, &size);
        nvs_close(nvs_handle);
    }

    if (strlen(ssid) == 0) {
        strcpy(ssid, WIFI_SSID);
        strcpy(pass, WIFI_PASSWORD);
    }

    ESP_LOGI(TAG, "Попытка подключения к SSID: %s", ssid);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL, &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL, &instance_got_ip));

    wifi_config_t wifi_config = { .sta = { .threshold.authmode = WIFI_AUTH_WPA2_PSK } };
    strcpy((char*)wifi_config.sta.ssid, ssid);
    strcpy((char*)wifi_config.sta.password, pass);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdFALSE, pdFALSE, 15000 / portTICK_PERIOD_MS);

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "✅ Успешное подключение к Wi-Fi");
        return ESP_OK;
    } else {
        ESP_LOGW(TAG, "⚠️ Подключение не удалось, запускаю Captive Portal...");
        start_ap_mode();
        return ESP_FAIL;
    }
}

esp_err_t get_wifi_status(void) {
    wifi_ap_record_t ap_info;
    return (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) ? ESP_OK : ESP_FAIL;
}

#pragma pack(push, 1)
typedef struct {
    uint16_t frame_id;
    uint16_t chunk_idx;
    uint16_t total_chunks;
    uint16_t chunk_len;
} udp_header_t;
#pragma pack(pop)

static void udp_stream_task(void *pvParameters) {
    ESP_LOGI(TAG, "🚀 Запуск UDP стриминга");

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in dest_addr;
    dest_addr.sin_addr.s_addr = inet_addr(UDP_SERVER_IP);
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(UDP_SERVER_PORT);

    uint16_t frame_counter = 0;
    uint8_t packet_buffer[sizeof(udp_header_t) + UDP_PAYLOAD_SIZE];

    while (1) {
        char rx_buffer[64];
        int len = recvfrom(sock, rx_buffer, sizeof(rx_buffer) - 1, 0, NULL, NULL);

        if (len > 0) {
            rx_buffer[len] = '\0';
            int h, v, b, c, s, wb, fs;

            // Парсим 7 параметров
            if (sscanf(rx_buffer, "CFG:%d,%d,%d,%d,%d,%d,%d", &h, &v, &b, &c, &s, &wb, &fs) == 7) {
                sensor_t *sens = esp_camera_sensor_get();
                if (sens) {
                    sens->set_hmirror(sens, h);
                    sens->set_vflip(sens, v);
                    sens->set_brightness(sens, b);
                    sens->set_contrast(sens, c);
                    sens->set_saturation(sens, s);
                    sens->set_wb_mode(sens, wb);

                    // Меняем разрешение
                    sens->set_framesize(sens, fs);

                    // ВАЖНО: Восстанавливаем DSP настройки сразу после смены разрешения
                    sens->set_aec2(sens, 1);
                    sens->set_reg(sens, 0x3a, 0x04, 0xff);
                    sens->set_reg(sens, 0x3e, 0x00, 0xff);
                    sens->set_reg(sens, 0x4f, 0x80, 0xff);
                    sens->set_reg(sens, 0x5b, 0x00, 0xff);
                    sens->set_reg(sens, 0x30, 0x04, 0xff);
                    sens->set_reg(sens, 0x31, 0x00, 0xff);
                    sens->set_reg(sens, 0x32, 0x24, 0xff);

                    // Сохраняем в память
                    nvs_handle_t nvs_handle;
                    if (nvs_open("storage", NVS_READWRITE, &nvs_handle) == ESP_OK) {
                        nvs_set_i32(nvs_handle, "cam_h", h);
                        nvs_set_i32(nvs_handle, "cam_v", v);
                        nvs_set_i32(nvs_handle, "cam_b", b);
                        nvs_set_i32(nvs_handle, "cam_c", c);
                        nvs_set_i32(nvs_handle, "cam_s", s);
                        nvs_set_i32(nvs_handle, "cam_wb", wb);
                        nvs_set_i32(nvs_handle, "cam_fs", fs);
                        nvs_commit(nvs_handle);
                        nvs_close(nvs_handle);
                    }
                    ESP_LOGI(TAG, "🔄 Настройки обновлены и сохранены в память!");
                }
            }
        }

        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            vTaskDelay(10 / portTICK_PERIOD_MS);
            continue;
        }

        uint16_t total_chunks = (fb->len + UDP_PAYLOAD_SIZE - 1) / UDP_PAYLOAD_SIZE;

        for (uint16_t i = 0; i < total_chunks; i++) {
            uint16_t offset = i * UDP_PAYLOAD_SIZE;
            uint16_t chunk_len = UDP_PAYLOAD_SIZE;
            if (offset + chunk_len > fb->len) chunk_len = fb->len - offset;

            udp_header_t header = {
                .frame_id = frame_counter, .chunk_idx = i,
                .total_chunks = total_chunks, .chunk_len = chunk_len
            };

            memcpy(packet_buffer, &header, sizeof(udp_header_t));
            memcpy(packet_buffer + sizeof(udp_header_t), fb->buf + offset, chunk_len);

            sendto(sock, packet_buffer, sizeof(udp_header_t) + chunk_len, 0,
                   (struct sockaddr *)&dest_addr, sizeof(dest_addr));

            esp_rom_delay_us(500);
        }

        frame_counter++;
        esp_camera_fb_return(fb);
        taskYIELD();
    }
}

void start_video_stream_task(void) {
    xTaskCreatePinnedToCore(&udp_stream_task, "udp_stream", 8192, NULL, 5, NULL, 1);
}