#ifndef __APP_PRIV_H__
#define __APP_PRIV_H__

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define DEFAULT_POWER       true
#define DEFAULT_HUE         180
#define DEFAULT_SATURATION  100
#define DEFAULT_BRIGHTNESS  25

/**
 * @brief Application Driver Initialization
 */
void app_driver_init(void);

/**
 * @brief Power & State control
 */
int app_driver_set_state(bool state);
bool app_driver_get_state(void);
void app_driver_toggle_state(void);

/**
 * @brief Brightness control (0 - 100%)
 */
int app_driver_set_brightness(uint8_t brightness);
uint8_t app_driver_get_brightness(void);
uint16_t app_driver_get_hue(void);
uint8_t app_driver_get_saturation(void);

/**
 * @brief Color Palette & Name control
 */
void app_driver_cycle_color(void);
void app_driver_set_color_idx(int idx);
const char* app_driver_get_color_name(void);
int app_driver_get_color_index(void);

/**
 * @brief Rainbow Mode control
 */
esp_err_t app_driver_toggle_rainbow(void);
esp_err_t app_driver_set_rainbow(bool enable);
bool app_driver_is_rainbow(void);

/**
 * @brief RainMaker Specific APIs
 */
esp_err_t app_light_set_power(bool power);
esp_err_t app_light_set_brightness(uint16_t brightness);
esp_err_t app_light_set_hue(uint16_t hue);
esp_err_t app_light_set_saturation(uint16_t saturation);
esp_err_t app_light_set(uint32_t hue, uint32_t saturation, uint32_t brightness);

/**
 * @brief Report current state to RainMaker cloud
 */
void app_driver_report_to_rainmaker(void);

/**
 * @brief Power Management APIs (Chapter 12, Section 12.4)
 */
esp_err_t app_pm_init(void);
esp_err_t app_pm_lock_acquire(void);
esp_err_t app_pm_lock_release(void);
esp_err_t app_pm_wifi_config_modem_sleep(void);
void app_pm_print_status(void);

#endif /**< __APP_PRIV_H__ */
