/*
 * ESP-IDF Power Management Header (Chapter 12 / Section 12.4)
 */

#ifndef __APP_PM_H__
#define __APP_PM_H__

#include <stdbool.h>
#include "esp_err.h"
#include "esp_pm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exported Section 12.4 APB Power Management Lock */
extern esp_pm_lock_handle_t s_pm_apb_lock;

/**
 * @brief Initialize Power Management subsystem (Dynamic Frequency Scaling & Light Sleep)
 * and create the s_pm_apb_lock (ESP_PM_APB_FREQ_MAX).
 */
esp_err_t app_pm_init(void);

/**
 * @brief Lock APB frequency at MAX (80MHz).
 * Called when light turns ON to guarantee stable, flicker-free PWM/RMT timings under DFS.
 */
esp_err_t app_pm_lock_acquire(void);

/**
 * @brief Release APB frequency lock.
 * Called when light turns OFF to allow ESP32-C3 to throttle APB/CPU frequency and enter Light Sleep.
 */
esp_err_t app_pm_lock_release(void);

/**
 * @brief Configure Wi-Fi Modem-sleep: WIFI_PS_MAX_MODEM and listen_interval (Section 12.4).
 * Allows Wi-Fi station to remain associated with AP and Cloud while sleeping between DTIM beacons.
 */
esp_err_t app_pm_wifi_config_modem_sleep(void);

/**
 * @brief Dump current Power Management locks, frequencies, and status to console
 */
void app_pm_print_status(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_PM_H__ */

