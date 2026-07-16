#include <stdio.h>
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "camera.h"
#include "wifi_streaming.h"

static const char *TAG = "MAIN";

void app_main(void)
{
    ESP_LOGI(TAG, "🚀 Запуск клиента потокового видео на ESP32-S3");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    if (init_ov3660_camera() == ESP_OK) {
        vTaskDelay(2000 / portTICK_PERIOD_MS);

        ESP_LOGI(TAG, "📶 Подключение к WiFi...");

        if (wifi_init_sta() == ESP_OK) {
            get_wifi_status();

            // Запускаем стриминг только если подключились к роутеру
            start_video_stream_task();
            ESP_LOGI(TAG, "🎥 Передача потока на VPS начата");
        } else {
            ESP_LOGE(TAG, "❌ Ошибка подключения. ESP32 работает в режиме настройки (AP).");
        }

        // Бесконечный цикл, не дающий завершиться главной задаче,
        // независимо от того, в каком мы режиме: STA (стриминг) или AP (настройка)
        while (1) {
            vTaskDelay(10000 / portTICK_PERIOD_MS);
            if (get_wifi_status() == ESP_OK) {
                // Здесь можно выводить телеметрию
            }
        }
    } else {
        ESP_LOGE(TAG, "💥 Ошибка камеры");
    }
}