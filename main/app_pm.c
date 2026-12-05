/*
 * Power Management Module (Chapter 12, Section 12.4 & Chapter 15)
 */

#include <stdio.h>
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_wifi.h"
#include "app_pm.h"
#include "app_priv.h"

#if CONFIG_PM_ENABLE

#define LIGHT_EXAMPLE_MAX_CPU_FREQ_MHZ (160)
#define LIGHT_EXAMPLE_MIN_CPU_FREQ_MHZ (10)
#define DEFAULT_WIFI_LISTEN_INTERVAL   (3)

static const char *TAG = "app_pm";
static bool g_pm_lock_acquired = false;

/* Section 12.4 APB Power Management Lock handle */
esp_pm_lock_handle_t s_pm_apb_lock = NULL;

esp_err_t app_pm_init(void)
{
    esp_pm_config_t pm_config = {
        .max_freq_mhz = LIGHT_EXAMPLE_MAX_CPU_FREQ_MHZ,
        .min_freq_mhz = LIGHT_EXAMPLE_MIN_CPU_FREQ_MHZ,
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
        .light_sleep_enable = true
#endif
    };
    esp_err_t err = esp_pm_configure(&pm_config);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "PM init: DFS 10-160MHz, LightSleep: %s",
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
                 "ON"
#else
                 "OFF"
#endif
        );
    }

    if (s_pm_apb_lock == NULL) {
        err = esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "l_apb", &s_pm_apb_lock);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "PM lock created: l_apb [ESP_PM_APB_FREQ_MAX]");
        }
    }
    return err;
}

esp_err_t app_pm_lock_acquire(void)
{
    if (!g_pm_lock_acquired) {
        if (s_pm_apb_lock) {
            esp_pm_lock_acquire(s_pm_apb_lock);
        }
        g_pm_lock_acquired = true;
        ESP_LOGI(TAG, "PM Lock: ACQUIRED [ESP_PM_APB_FREQ_MAX] -> APB 80MHz (Light ON)");
    }
    return ESP_OK;
}

esp_err_t app_pm_lock_release(void)
{
    if (g_pm_lock_acquired) {
        if (s_pm_apb_lock) {
            esp_pm_lock_release(s_pm_apb_lock);
        }
        g_pm_lock_acquired = false;
        ESP_LOGI(TAG, "PM Lock: RELEASED [ESP_PM_APB_FREQ_MAX] -> Light Sleep / ~2.24mA (Light OFF)");
    }
    return ESP_OK;
}

esp_err_t app_pm_wifi_config_modem_sleep(void)
{
    wifi_config_t wifi_cfg;
    if (esp_wifi_get_config(WIFI_IF_STA, &wifi_cfg) == ESP_OK) {
        wifi_cfg.sta.listen_interval = DEFAULT_WIFI_LISTEN_INTERVAL;
        esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
    }
    esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
    ESP_LOGI(TAG, "Wi-Fi Modem-sleep: WIFI_PS_MAX_MODEM (listen_interval=%d)", DEFAULT_WIFI_LISTEN_INTERVAL);
    return ESP_OK;
}

void app_pm_print_status(void)
{
    ESP_LOGI(TAG, "PM Status: %s | Wi-Fi: WIFI_PS_MAX_MODEM",
             g_pm_lock_acquired ? "ACQUIRED [ESP_PM_APB_FREQ_MAX]" : "RELEASED [Light Sleep]");
}

#else

esp_pm_lock_handle_t s_pm_apb_lock = NULL;

esp_err_t app_pm_init(void) { return ESP_OK; }
esp_err_t app_pm_lock_acquire(void) { return ESP_OK; }
esp_err_t app_pm_lock_release(void) { return ESP_OK; }
esp_err_t app_pm_wifi_config_modem_sleep(void) { return ESP_OK; }
void app_pm_print_status(void) {}

#endif
