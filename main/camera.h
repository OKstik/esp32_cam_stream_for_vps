#ifndef CAMERA_H
#define CAMERA_H

#include "esp_camera.h"
#include "esp_err.h"
#include "sensor.h"

// Объявления функций
esp_err_t init_ov3660_camera(void);

#endif // CAMERA_H