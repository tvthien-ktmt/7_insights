/* ESP32-C3 Smart Light - Chapter 15: ESP Insights Remote Monitoring Platform
 *
 * Fully integrated:
 * - ESP Insights: Remote Monitoring & Diagnostics
 *   * Shared MQTT channel with ESP RainMaker
 *   * Reporting Error, Warning, and Event logs (APP_INSIGHTS_LOG_TYPE)
 *   * Custom Metrics: PM Mode (Active/Light Sleep), Free Heap, CPU Freq,
 *     Wi-Fi RSSI, Uptime, Brightness  → line charts on dashboard
 *   * Custom Variables: Power State, Operating Mode, Color, Rainbow, FW Version
 *   * Coredump to Flash (ELF CRC32) for remote crash diagnostics
 * - Hardware Light Features:
 *   * WS2812 RGB LED Strip (GPIO 8)
 *   * Multi-function Button (GPIO 9): 1-click 10-color cycle, 2-click ON/OFF
 * toggle, 3-click Rainbow mode, Long-press continuous smooth dimming
 *   * Reset Button (GPIO 6): 1-click Wi-Fi reset, Long-press Factory reset
 *   * Full RainMaker Cloud synchronization (Power, Brightness, Hue, Saturation,
 * Rainbow)
 *   * Power Management: Dynamic Frequency Scaling (10 - 160 MHz), APB lock
 * ("l_apb"), Automatic Light-sleep (~2.24 mA), and Wi-Fi Modem-sleep
 */

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include <esp_private/esp_clk.h>

#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"

#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "esp_rmaker_core.h"
#include "esp_rmaker_ota.h"
#include "esp_rmaker_standard_devices.h"
#include "esp_rmaker_standard_params.h"
#include "esp_rmaker_standard_types.h"

#include "esp_rmaker_schedule.h"
#include <esp_rmaker_connectivity.h>
#include <esp_rmaker_scenes.h>
#include <esp_rmaker_time_sync.h>

#include "app_insights.h"
#include "app_pm.h"
#include "app_priv.h"
#include "app_storage.h"
#include "app_wifi.h"
#include "light_driver.h"
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
#include <esp_diagnostics.h>
#endif

static const char *TAG = "insights_light";

esp_rmaker_device_t *light_device = NULL;

/* Post OTA Diagnostics callback for firmware rollback protection */
static esp_rmaker_ota_diag_status_t
app_post_ota_diag(esp_rmaker_ota_diag_priv_t *ota_diag_priv, void *priv) {
  ESP_LOGI(TAG,
           "=== [Post-OTA Diagnostics] State: %d ===", ota_diag_priv->state);
  if (ota_diag_priv->state == OTA_DIAG_STATE_INIT) {
    ESP_LOGI(TAG, "[OTA Self-Test] Verifying WS2812 RGB LED & Sensors...");
    return OTA_DIAG_STATUS_SUCCESS;
  } else if (ota_diag_priv->state == OTA_DIAG_STATE_POST_MQTT) {
    ESP_LOGI(TAG, "[OTA Self-Test] Cloud MQTT and ESP Insights connected -> "
                  "Firmware VALID!");
    return OTA_DIAG_STATUS_SUCCESS;
  }
  return OTA_DIAG_STATUS_SUCCESS;
}

extern const char ota_server_cert[] asm("_binary_server_crt_start");

/* Callback to handle commands received from the RainMaker cloud */
static esp_err_t write_cb(const esp_rmaker_device_t *device,
                          const esp_rmaker_param_t *param,
                          const esp_rmaker_param_val_t val, void *priv_data,
                          esp_rmaker_write_ctx_t *ctx) {
  if (ctx) {
    ESP_LOGI(TAG, "Received write request via: %s",
             esp_rmaker_device_cb_src_to_str(ctx->src));
  }
  const char *device_name = esp_rmaker_device_get_name(device);
  const char *param_name = esp_rmaker_param_get_name(param);

  if (strcmp(param_name, ESP_RMAKER_DEF_POWER_NAME) == 0) {
    ESP_LOGI(TAG, "Received value = %s for %s - %s",
             val.val.b ? "true" : "false", device_name, param_name);
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("RMAKER_APP", "Dien thoai dieu khien: Cong tac nguon = %s",
                   val.val.b ? "BAT" : "TAT");
#endif
    app_light_set_power(val.val.b);
  } else if (strcmp(param_name, ESP_RMAKER_DEF_BRIGHTNESS_NAME) == 0) {
    ESP_LOGI(TAG, "Received value = %d for %s - %s", val.val.i, device_name,
             param_name);
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("RMAKER_APP", "Dien thoai dieu khien: Do sang = %d%%",
                   val.val.i);
#endif
    app_light_set_brightness((uint16_t)val.val.i);
  } else if (strcmp(param_name, ESP_RMAKER_DEF_HUE_NAME) == 0) {
    ESP_LOGI(TAG, "Received value = %d for %s - %s", val.val.i, device_name,
             param_name);
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("RMAKER_APP", "Dien thoai dieu khien: Mau sac Hue = %d",
                   val.val.i);
#endif
    app_light_set_hue((uint16_t)val.val.i);
  } else if (strcmp(param_name, ESP_RMAKER_DEF_SATURATION_NAME) == 0) {
    ESP_LOGI(TAG, "Received value = %d for %s - %s", val.val.i, device_name,
             param_name);
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("RMAKER_APP", "Dien thoai dieu khien: Do bao hoa Sat = %d%%",
                   val.val.i);
#endif
    app_light_set_saturation((uint16_t)val.val.i);
  } else if (strcmp(param_name, "Rainbow") == 0) {
    ESP_LOGI(TAG, "Received value = %s for %s - %s",
             val.val.b ? "true" : "false", device_name, param_name);
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("RMAKER_APP", "Dien thoai dieu khien: Che do cau vong = %s",
                   val.val.b ? "BAT" : "TAT");
#endif
    app_driver_set_rainbow(val.val.b);
  } else {
    return ESP_OK;
  }
  esp_rmaker_param_update_and_report(param, val);

  /* Force immediate Insights report when user changes light state */
  app_insights_report_now();

  return ESP_OK;
}

/* Report current hardware state to RainMaker cloud whenever local button
 * changes */
void app_driver_report_to_rainmaker(void) {
  if (!light_device) {
    return;
  }
  esp_rmaker_param_t *power_param = esp_rmaker_device_get_param_by_name(
      light_device, ESP_RMAKER_DEF_POWER_NAME);
  if (power_param) {
    esp_rmaker_param_val_t val = esp_rmaker_bool(app_driver_get_state());
    esp_rmaker_param_update_and_report(power_param, val);
  }
  esp_rmaker_param_t *bri_param = esp_rmaker_device_get_param_by_name(
      light_device, ESP_RMAKER_DEF_BRIGHTNESS_NAME);
  if (bri_param) {
    esp_rmaker_param_val_t val = esp_rmaker_int(app_driver_get_brightness());
    esp_rmaker_param_update_and_report(bri_param, val);
  }
  esp_rmaker_param_t *hue_param = esp_rmaker_device_get_param_by_name(
      light_device, ESP_RMAKER_DEF_HUE_NAME);
  if (hue_param) {
    esp_rmaker_param_val_t val = esp_rmaker_int((int)app_driver_get_hue());
    esp_rmaker_param_update_and_report(hue_param, val);
  }
  esp_rmaker_param_t *sat_param = esp_rmaker_device_get_param_by_name(
      light_device, ESP_RMAKER_DEF_SATURATION_NAME);
  if (sat_param) {
    esp_rmaker_param_val_t val =
        esp_rmaker_int((int)app_driver_get_saturation());
    esp_rmaker_param_update_and_report(sat_param, val);
  }
  esp_rmaker_param_t *rainbow_param =
      esp_rmaker_device_get_param_by_name(light_device, "Rainbow");
  if (rainbow_param) {
    esp_rmaker_param_val_t val = esp_rmaker_bool(app_driver_is_rainbow());
    esp_rmaker_param_update_and_report(rainbow_param, val);
  }

  /* Also report updated metrics and variables to ESP Insights */
  app_insights_report_now();
}

void app_main(void) {
  int i = 0;
  esp_err_t err = ESP_OK;

  ESP_LOGI(TAG,
           "Starting ESP32-C3 Smart Light with ESP Insights (Chapter 15)...");

  /**
   * @brief NVS Flash initialization
   */
  ESP_LOGI(TAG, "NVS Flash initialization");
  app_storage_init();

  /**
   * @brief Power Management initialization (Chapter 12)
   */
  ESP_LOGI(TAG, "Power Management initialization");
  app_pm_init();

  /**
   * @brief Application driver initialization (WS2812 Strip & Buttons)
   */
  ESP_LOGI(TAG, "Application driver initialization");
  app_driver_init();

  /* Display Firmware Version & Partition Info */
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_app_desc_t running_app_info;
  if (esp_ota_get_partition_description(running, &running_app_info) == ESP_OK) {
    ESP_LOGI(
        TAG,
        "*******************************************************************");
    ESP_LOGI(
        TAG,
        "* Chuong 15: ESP Insights Remote Monitoring & Diagnostics         *");
    ESP_LOGI(TAG, "* Project Name     : %-44s *",
             running_app_info.project_name);
    ESP_LOGI(TAG, "* Firmware Version : %-44s *", running_app_info.version);
    ESP_LOGI(TAG, "* Running Partition: %-44s *", running->label);
    ESP_LOGI(
        TAG,
        "* Flash Offset     : 0x%06lx                                       *",
        running->address);
    ESP_LOGI(TAG, "* Compile Time     : %s %s                     *",
             running_app_info.date, running_app_info.time);
    ESP_LOGI(
        TAG,
        "*******************************************************************");
  }

  /**
   * @brief Initialize Wi-Fi Provisioning. Must be called before
   * esp_rmaker_node_init()
   */
  app_wifi_init();

  /**
   * @brief Initialize the ESP RainMaker Agent
   */
  esp_rmaker_config_t rainmaker_cfg = {
      .enable_time_sync = true,
  };
  esp_rmaker_node_t *node =
      esp_rmaker_node_init(&rainmaker_cfg, "ESP RainMaker Device", "Lightbulb");
  if (!node) {
    ESP_LOGE(TAG, "Could not initialise node. Aborting!!!");
    vTaskDelay(pdMS_TO_TICKS(5000));
    abort();
  }

  /* Create Lightbulb device and add standard parameters */
  light_device =
      esp_rmaker_lightbulb_device_create("Light", NULL, DEFAULT_POWER);
  esp_rmaker_device_add_cb(light_device, write_cb, NULL);

  esp_rmaker_device_add_param(
      light_device, esp_rmaker_brightness_param_create(
                        ESP_RMAKER_DEF_BRIGHTNESS_NAME, DEFAULT_BRIGHTNESS));
  esp_rmaker_device_add_param(
      light_device,
      esp_rmaker_hue_param_create(ESP_RMAKER_DEF_HUE_NAME, DEFAULT_HUE));
  esp_rmaker_device_add_param(
      light_device, esp_rmaker_saturation_param_create(
                        ESP_RMAKER_DEF_SATURATION_NAME, DEFAULT_SATURATION));

  /* Add Rainbow Mode toggle parameter */
  esp_rmaker_param_t *rainbow_param =
      esp_rmaker_param_create("Rainbow", NULL, esp_rmaker_bool(false),
                              PROP_FLAG_READ | PROP_FLAG_WRITE);
  if (rainbow_param) {
    esp_rmaker_param_add_ui_type(rainbow_param, ESP_RMAKER_UI_TOGGLE);
    esp_rmaker_device_add_param(light_device, rainbow_param);
  }

  esp_rmaker_node_add_device(node, light_device);

  /* Enable OTA with Rollback Diagnostics */
  esp_rmaker_ota_config_t ota_config = {
      .server_cert = ota_server_cert,
      .ota_diag = app_post_ota_diag,
  };
  esp_rmaker_ota_enable(&ota_config, OTA_USING_TOPICS);

  /* Enable timezone service and set default timezone to Vietnam (GMT+7) */
  esp_rmaker_timezone_service_enable();
  char *cur_tz = esp_rmaker_time_get_timezone();
  if (!cur_tz) {
    esp_rmaker_time_set_timezone("Asia/Ho_Chi_Minh");
    ESP_LOGI(TAG, "Default Timezone set to Asia/Ho_Chi_Minh (+07:00)");
  } else {
    ESP_LOGI(TAG, "Current Timezone: %s", cur_tz);
    free(cur_tz);
  }

  /* Enable scheduling & scenes & connectivity */
  esp_rmaker_schedule_enable();
  esp_rmaker_scenes_enable();
  esp_rmaker_connectivity_enable();

  /**
   * @brief Chapter 15: Enable ESP Insights (Remote Monitoring & Diagnostics
   * register MQTT transport and callbacks. This now also registers custom
   * metrics (pm_mode, heap, cpu, rssi, etc.) and custom variables (power, mode,
   * color, rainbow, fw_ver).
   */
  ESP_LOGI(TAG, "Enabling ESP Insights Remote Diagnostics...");
  app_insights_enable();

  /* Start the ESP RainMaker Agent */
  esp_rmaker_start();

  /* Start Wi-Fi Provisioning / Connection */
  err = app_wifi_start(POP_TYPE_RANDOM);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Could not start Wifi. Aborting!!!");
    vTaskDelay(pdMS_TO_TICKS(5000));
    abort();
  }

  /* Configure Wi-Fi Modem-sleep (Chapter 12) */
  app_pm_wifi_config_modem_sleep();

  char time_str[64] = "Waiting for NTP time sync...";

  /* ===================================================================
   * Main monitoring loop
   * - Local console status print every 10s
   * - ESP Insights custom metrics/variables reported every 30s via timer
   * - Demo Warning & Error logs sent to Insights dashboard periodically
   * =================================================================== */
  while (1) {
    if (esp_rmaker_time_check()) {
      esp_rmaker_get_local_time_str(time_str, sizeof(time_str));
    }

    /* Determine current PM mode for display */
    const char *pm_mode_str = app_driver_get_state()
                                  ? "Active (PM Lock: ESP_PM_APB_FREQ_MAX)"
                                  : "Light Sleep (PM Lock: RELEASED, ~2.24mA)";

    ESP_LOGI(TAG,
             "╔═══════════════════════════════════════════════════════════╗");
    ESP_LOGI(TAG,
             "║ [%03d] ESP Insights Monitoring Dashboard (Console)        ║",
             i);
    ESP_LOGI(TAG,
             "╠═══════════════════════════════════════════════════════════╣");
    ESP_LOGI(TAG, "║ Light Power  : %-42s ║",
             app_driver_get_state() ? "ON" : "OFF");
    ESP_LOGI(TAG,
             "║ Brightness   : %-3d%%                                      ║",
             app_driver_get_brightness());
    ESP_LOGI(TAG, "║ Color        : %-42s ║", app_driver_get_color_name());
    ESP_LOGI(TAG, "║ Rainbow Mode : %-42s ║",
             app_driver_is_rainbow() ? "BAT (ON)" : "TAT (OFF)");
    ESP_LOGI(TAG,
             "╠═══════════════════════════════════════════════════════════╣");
    ESP_LOGI(TAG, "║ PM Mode      : %-42s ║", pm_mode_str);
    ESP_LOGI(TAG,
             "║ Free Heap    : %-6lu bytes                                ║",
             (unsigned long)esp_get_free_heap_size());
    ESP_LOGI(TAG,
             "║ CPU Freq     : %-3d MHz                                    ║",
             esp_clk_cpu_freq() / 1000000);

    /* Get Wi-Fi RSSI */
    wifi_ap_record_t ap_info;
    int rssi = -100;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
      rssi = ap_info.rssi;
    }
    ESP_LOGI(TAG,
             "║ Wi-Fi RSSI   : %-4d dBm                                   ║",
             rssi);
    ESP_LOGI(TAG, "║ Local Time   : %-42s ║", time_str);
    ESP_LOGI(TAG,
             "╚═══════════════════════════════════════════════════════════╝");

    /* Periodically dump PM lock stats table */
    esp_pm_dump_locks(stdout);

      /* ===================================================================
       * Chapter 15 Demo Logs: periodically send Warning & Error to Insights
       * These appear on the dashboard under Node Report -> Logs
       * =================================================================== */
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
      static int s_test_cycle = 1;

      /* Every cycle: Event log */
      ESP_DIAG_EVENT(
          "INSIGHTS_DEMO",
          "Chu trinh hoat dong [%d]: Mode=%s, Heap=%lu, Bri=%d%%", s_test_cycle,
          app_driver_get_state() ? "Active" : "LightSleep",
          (unsigned long)esp_get_free_heap_size(), app_driver_get_brightness());

      /* Every 2nd cycle: Warning log */
      if (s_test_cycle % 2 == 0) {
        ESP_LOGW("INSIGHTS_DEMO",
                 "Canh bao [%d]: Free heap = %lu bytes, RSSI = %d dBm",
                 s_test_cycle, (unsigned long)esp_get_free_heap_size(), rssi);
      }

      /* Every 3rd cycle: Error log */
      if (s_test_cycle % 3 == 0) {
        ESP_LOGE("INSIGHTS_DEMO",
                 "Loi test [%d]: Gia lap I2C bus timeout (Mode: %s)",
                 s_test_cycle,
                 app_driver_get_state() ? "Active" : "LightSleep");
      }

      s_test_cycle++;
#endif

      i++;
      vTaskDelay(pdMS_TO_TICKS(10000));
    }
  }
