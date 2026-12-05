#pragma once

#include <esp_err.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Enable ESP Insights remote diagnostics in the application
 *
 * Configures ESP Insights to share ESP RainMaker's MQTT connection,
 * sets log filters to ERROR | WARNING | EVENT, and starts diagnostics:
 *
 * Custom Metrics (line chart on dashboard):
 *   - pm_mode:      0 = Light Sleep (idle), 1 = Active (PM lock acquired)
 *   - free_heap:    Free internal heap in bytes
 *   - cpu_freq:     Current CPU frequency in MHz
 *   - wifi_rssi_c:  Wi-Fi signal strength (dBm)
 *   - uptime_s:     Seconds since boot
 *   - brightness:   LED brightness 0-100%
 *
 * Custom Variables (table on dashboard):
 *   - dev_power:    "ON" / "OFF"
 *   - dev_mode:     "Active (PM Lock Acquired, APB 80MHz)" or
 *                   "Light Sleep (PM Released, ~2.24mA)"
 *   - color_name:   Current color name
 *   - rainbow:      "BAT" / "TAT"
 *   - fw_ver:       Firmware version string
 *
 * @return ESP_OK on success, error code otherwise.
 */
esp_err_t app_insights_enable(void);

/**
 * @brief Force an immediate diagnostics report (metrics + variables)
 * outside the periodic timer cycle.
 */
void app_insights_report_now(void);

#ifdef __cplusplus
}
#endif
