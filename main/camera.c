#include "camera.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "nvs.h"

static const char *TAG = "OV3660_CAMERA";

// ── OV3660 Pin Map для ESP32-S3 DevKit N16R8 ─────────────────
#define CAM_PIN_PWDN    38
#define CAM_PIN_RESET   -1
#define CAM_PIN_XCLK    15
#define CAM_PIN_SIOD    4
#define CAM_PIN_SIOC    5

// Пины данных
#define CAM_PIN_D0      11
#define CAM_PIN_D1      9
#define CAM_PIN_D2      8
#define CAM_PIN_D3      10
#define CAM_PIN_D4      12
#define CAM_PIN_D5      18
#define CAM_PIN_D6      17
#define CAM_PIN_D7      16

// Пины синхронизации
#define CAM_PIN_VSYNC   6
#define CAM_PIN_HREF    7
#define CAM_PIN_PCLK    13

// Структура конфигурации камеры
static camera_config_t camera_config = {
    .pin_pwdn = CAM_PIN_PWDN,
    .pin_reset = CAM_PIN_RESET,
    .pin_xclk = CAM_PIN_XCLK,
    .pin_sccb_sda = CAM_PIN_SIOD,
    .pin_sccb_scl = CAM_PIN_SIOC,

    .pin_d7 = CAM_PIN_D7,
    .pin_d6 = CAM_PIN_D6,
    .pin_d5 = CAM_PIN_D5,
    .pin_d4 = CAM_PIN_D4,
    .pin_d3 = CAM_PIN_D3,
    .pin_d2 = CAM_PIN_D2,
    .pin_d1 = CAM_PIN_D1,
    .pin_d0 = CAM_PIN_D0,
    .pin_vsync = CAM_PIN_VSYNC,
    .pin_href = CAM_PIN_HREF,
    .pin_pclk = CAM_PIN_PCLK,

    // Настройки частоты
    .xclk_freq_hz = 20000000,
    .ledc_timer = LEDC_TIMER_0,
    .ledc_channel = LEDC_CHANNEL_0,

    // Настройки изображения
    .pixel_format = PIXFORMAT_JPEG,

    // ВАЖНО: Выделяем память под максимальное разрешение, чтобы потом переключать "вниз"
    .frame_size = FRAMESIZE_UXGA,

    .jpeg_quality = 12,
    .fb_count = 3,                      // Снижаем до 3, чтобы UXGA влезло в память
    .fb_location = CAMERA_FB_IN_PSRAM,
    .grab_mode = CAMERA_GRAB_WHEN_EMPTY
};

// Инициализация камеры
esp_err_t init_ov3660_camera(void)
{
    ESP_LOGI(TAG, "Запуск инициализации камеры OV3660...");

    esp_err_t err = esp_camera_init(&camera_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка инициализации камеры: 0x%x", err);
        return err;
    }

    sensor_t *s = esp_camera_sensor_get();
    if (s == NULL) {
        ESP_LOGE(TAG, "Не удалось получить доступ к сенсору камеры");
        return ESP_FAIL;
    }

    if (s->id.PID == OV3660_PID) {
        ESP_LOGI(TAG, "✅ Сенсор OV3660 успешно обнаружен!");
        ESP_LOGI(TAG, "ID сенсора: 0x%04X", s->id.PID);

        ESP_LOGI(TAG, "Применение базовых настроек драйвера...");

        s->set_brightness(s, 0);
        s->set_contrast(s, 0);
        s->set_saturation(s, 0);
        s->set_sharpness(s, 0);
        s->set_denoise(s, 0);

        s->set_quality(s, 12);
        s->set_gainceiling(s, GAINCEILING_2X);

        s->set_gain_ctrl(s, 1);
        s->set_exposure_ctrl(s, 1);
        s->set_whitebal(s, 1);
        s->set_awb_gain(s, 1);
        s->set_wb_mode(s, 0);

        s->set_hmirror(s, 0);
        s->set_vflip(s, 0);
        s->set_colorbar(s, 0);
        s->set_dcw(s, 1);
        s->set_bpc(s, 0);
        s->set_wpc(s, 1);
        s->set_raw_gma(s, 1);
        s->set_lenc(s, 1);

    } else {
        ESP_LOGW(TAG, "⚠️ Обнаруженный ID сенсора: 0x%04X (Ожидался OV3660: 0x%04X)",
                 s->id.PID, OV3660_PID);
    }

    // --- ВОССТАНОВЛЕНИЕ НАСТРОЕК ИЗ ПАМЯТИ ---
    ESP_LOGI(TAG, "Загрузка сохраненных настроек из NVS...");
    nvs_handle_t nvs_handle;
    if (nvs_open("storage", NVS_READONLY, &nvs_handle) == ESP_OK) {
        int32_t val;
        if (nvs_get_i32(nvs_handle, "cam_h", &val) == ESP_OK) s->set_hmirror(s, val);
        if (nvs_get_i32(nvs_handle, "cam_v", &val) == ESP_OK) s->set_vflip(s, val);
        if (nvs_get_i32(nvs_handle, "cam_b", &val) == ESP_OK) s->set_brightness(s, val);
        if (nvs_get_i32(nvs_handle, "cam_c", &val) == ESP_OK) s->set_contrast(s, val);
        if (nvs_get_i32(nvs_handle, "cam_s", &val) == ESP_OK) s->set_saturation(s, val);
        if (nvs_get_i32(nvs_handle, "cam_wb", &val) == ESP_OK) s->set_wb_mode(s, val);
        if (nvs_get_i32(nvs_handle, "cam_fs", &val) == ESP_OK) s->set_framesize(s, val);
        nvs_close(nvs_handle);
        ESP_LOGI(TAG, "✅ Пользовательские настройки успешно восстановлены");
    } else {
        ESP_LOGI(TAG, "ℹ️ Нет сохраненных настроек, используются стандартные");
    }

    // --- ПРИМЕНЯЕМ МАГИЮ РЕГИСТРОВ В САМОМ КОНЦЕ ---
    ESP_LOGI(TAG, "Применение прямых правок регистров (DSP Tweaks)...");
    s->set_aec2(s, 1);
    s->set_reg(s, 0x3a, 0x04, 0xff);
    s->set_reg(s, 0x3e, 0x00, 0xff);
    s->set_reg(s, 0x4f, 0x80, 0xff);
    s->set_reg(s, 0x5b, 0x00, 0xff);
    s->set_reg(s, 0x30, 0x04, 0xff);
    s->set_reg(s, 0x31, 0x00, 0xff);
    s->set_reg(s, 0x32, 0x24, 0xff);
    ESP_LOGI(TAG, "✅ DSP Tweaks зафиксированы");

    ESP_LOGI(TAG, "✅ Инициализация камеры полностью завершена");
    return ESP_OK;
}