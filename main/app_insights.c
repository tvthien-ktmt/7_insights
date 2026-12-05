/*
 * ESP Insights Remote Diagnostics Integration for ESP32-C3 Smart Light
 * Chapter 15: ESP Insights Remote Monitoring Platform
 *
 * Implements:
 * - Shared MQTT channel with ESP RainMaker (.publish = esp_rmaker_mqtt_publish)
 * - Error, Warning, and Event cloud logging (APP_INSIGHTS_LOG_TYPE)
 * - Custom Metrics:
 *     * pm_mode: 1 = Active (Light ON, APB 80MHz), 0 = Light Sleep (~2.24mA)
 *     * free_heap: Free internal heap in bytes
 *     * cpu_freq: Current CPU frequency in MHz
 *     * wifi_rssi: Wi-Fi signal strength in dBm
 *     * uptime_s: System uptime in seconds
 *     * brightness: Current brightness 0-100%
 * - Custom Variables:
 *     * dev_power: "ON" / "OFF"
 *     * dev_mode: Detailed operating mode description
 *     * color_name: Current color name
 *     * rainbow: "BAT" / "TAT"
 *     * fw_ver: Firmware version string
 *     * wifi_sleep: "WIFI_PS_MAX_MODEM"
 * - Immediate & periodic cloud transmission using esp_insights_send_data()
 */

#include <stdio.h>
#include <string.h>
#include <esp_err.h>
#include <esp_log.h>
#include <esp_event.h>
#include <esp_wifi.h>
#include <esp_pm.h>
#include <esp_timer.h>
#include <esp_private/esp_clk.h>
#include <esp_ota_ops.h>
#include <esp_app_format.h>

#include "sdkconfig.h"

#ifdef CONFIG_ESP_INSIGHTS_ENABLED
#include <esp_insights.h>
#include <esp_diagnostics.h>
#include <esp_diagnostics_metrics.h>
#include <esp_diagnostics_variables.h>
#include <esp_diagnostics_system_metrics.h>
#include <esp_diagnostics_network_variables.h>
#include <esp_rmaker_core.h>
#include <esp_rmaker_mqtt.h>
#include <esp_rmaker_common_events.h>

#include "app_priv.h"
#include "app_pm.h"

#define TAG "app_insights"

/* Chapter 15 Log type: ERROR | WARNING | EVENT */
#define APP_INSIGHTS_LOG_TYPE (ESP_DIAG_LOG_TYPE_ERROR | \
                               ESP_DIAG_LOG_TYPE_WARNING | \
                               ESP_DIAG_LOG_TYPE_EVENT)

#define INSIGHTS_TOPIC_SUFFIX "diagnostics/from-node"
#define INSIGHTS_TOPIC_RULE   "insights_message_delivery"

/* =========================================================================
 * Metadata Version Compatibility Helpers
 * (Supports both CONFIG_ESP_INSIGHTS_META_VERSION_10 and standard API)
 * ========================================================================= */
#ifdef CONFIG_ESP_INSIGHTS_META_VERSION_10
#define DIAG_METRICS_ADD_INT(tag, key, val)       esp_diag_metrics_add_int(key, val)
#define DIAG_METRICS_ADD_UINT(tag, key, val)      esp_diag_metrics_add_uint(key, val)
#define DIAG_METRICS_ADD_UNIT(tag, key, unit)     esp_diag_metrics_add_unit(key, unit)
#define DIAG_VARIABLE_ADD_STR(tag, key, str)      esp_diag_variable_add_str(key, str)
#define DIAG_VARIABLE_ADD_INT(tag, key, val)      esp_diag_variable_add_int(key, val)
#define DIAG_VARIABLE_ADD_UINT(tag, key, val)     esp_diag_variable_add_uint(key, val)
#define DIAG_VARIABLE_ADD_BOOL(tag, key, val)     esp_diag_variable_add_bool(key, val)
#else
#define DIAG_METRICS_ADD_INT(tag, key, val)       esp_diag_metrics_report_int(tag, key, val)
#define DIAG_METRICS_ADD_UINT(tag, key, val)      esp_diag_metrics_report_uint(tag, key, val)
#define DIAG_METRICS_ADD_UNIT(tag, key, unit)     esp_diag_metrics_add_unit(tag, key, unit)
#define DIAG_VARIABLE_ADD_STR(tag, key, str)      esp_diag_variable_report_str(tag, key, str)
#define DIAG_VARIABLE_ADD_INT(tag, key, val)      esp_diag_variable_report_int(tag, key, val)
#define DIAG_VARIABLE_ADD_UINT(tag, key, val)     esp_diag_variable_report_uint(tag, key, val)
#define DIAG_VARIABLE_ADD_BOOL(tag, key, val)     esp_diag_variable_report_bool(tag, key, val)
#endif

/* =========================================================================
 * Custom Metrics Keys (Line Charts on Dashboard)
 * ========================================================================= */
#define METRICS_TAG          "app"
#define KEY_PM_MODE          "pm_mode"
#define KEY_FREE_HEAP        "free_heap"
#define KEY_CPU_FREQ         "cpu_freq"
#define KEY_WIFI_RSSI        "wifi_rssi"
#define KEY_UPTIME_SEC       "uptime_s"
#define KEY_BRIGHTNESS       "brightness"

/* =========================================================================
 * Custom Variables Keys (Table / Status on Dashboard)
 * ========================================================================= */
#define VAR_TAG              "app"
#define KEY_DEV_POWER        "dev_power"
#define KEY_DEV_MODE         "dev_mode"
#define KEY_COLOR_NAME       "color_name"
#define KEY_RAINBOW          "rainbow"
#define KEY_FW_VERSION       "fw_ver"
#define KEY_WIFI_PS          "wifi_ps"

/* Timer for periodic diagnostics reporting (every 20 seconds) */
#define DIAG_REPORT_INTERVAL_SEC  20
static esp_timer_handle_t s_diag_timer = NULL;

/* MQTT Transport callback using RainMaker MQTT publish */
static int app_insights_data_send(void *data, size_t len)
{
    char topic[128];
    int msg_id = -1;
    if (!data) {
        return 0;
    }
    char *node_id = esp_rmaker_get_node_id();
    if (!node_id) {
        return -1;
    }
    if (!esp_rmaker_mqtt_is_budget_available()) {
        return ESP_FAIL;
    }
    esp_rmaker_create_mqtt_topic(topic, sizeof(topic), INSIGHTS_TOPIC_SUFFIX, INSIGHTS_TOPIC_RULE);
    esp_rmaker_mqtt_publish(topic, data, len, RMAKER_MQTT_QOS1, &msg_id);
    return msg_id;
}

/* Event handler to notify Insights transport when MQTT messages are delivered */
static void rmaker_common_event_handler(void *arg, esp_event_base_t event_base,
                                        int32_t event_id, void *event_data)
{
    if (event_base != RMAKER_COMMON_EVENT) {
        return;
    }
    esp_insights_transport_event_data_t data;
    switch (event_id) {
    case RMAKER_MQTT_EVENT_PUBLISHED:
        memset(&data, 0, sizeof(data));
        data.msg_id = *(int *)event_data;
        esp_event_post(INSIGHTS_EVENT, INSIGHTS_EVENT_TRANSPORT_SEND_SUCCESS,
                       &data, sizeof(data), portMAX_DELAY);
        break;
#ifdef CONFIG_MQTT_REPORT_DELETED_MESSAGES
    case RMAKER_MQTT_EVENT_MSG_DELETED:
        memset(&data, 0, sizeof(data));
        data.msg_id = *(int *)event_data;
        esp_event_post(INSIGHTS_EVENT, INSIGHTS_EVENT_TRANSPORT_SEND_FAILED,
                       &data, sizeof(data), portMAX_DELAY);
        break;
#endif
    default:
        break;
    }
}

/* Structure matching Section 15.3 for registering MQTT transport */
typedef struct {
    esp_err_t (*publish)(const char *topic, void *data, size_t len, uint8_t qos, int *msg_id);
    esp_err_t (*subscribe)(const char *topic, void (*cb)(const char *topic, void *payload, size_t payload_len, void *priv_data), uint8_t qos, void *priv_data);
} esp_insights_mqtt_config_t;

/**
 * @brief Configure ESP Insights to share the existing MQTT connection with ESP RainMaker.
 */
static esp_err_t esp_insights_mqtt_setup(esp_insights_mqtt_config_t *mqtt_config)
{
    (void)mqtt_config;
    esp_insights_transport_config_t transport = {
        .callbacks.data_send = app_insights_data_send,
    };
    return esp_insights_transport_register(&transport);
}

/**
 * @brief Register all custom metrics for the ESP Insights dashboard.
 *
 * pm_mode:
 *   1 = Active / Hoat dong binh thuong (Light ON, Lock APB 80MHz)
 *   0 = Light Sleep (Light OFF, Lock RELEASED, ~2.24mA)
 */
static void register_custom_metrics(void)
{
    /* PM Mode: 0 = Light Sleep (idle), 1 = Active (PM lock held) */
    esp_diag_metrics_register(METRICS_TAG, KEY_PM_MODE,
                              "PM Mode (0=Sleep, 1=Active)", "power", ESP_DIAG_DATA_TYPE_INT);

    /* Free heap in bytes */
    esp_diag_metrics_register(METRICS_TAG, KEY_FREE_HEAP,
                              "Free Heap", "heap", ESP_DIAG_DATA_TYPE_UINT);
    DIAG_METRICS_ADD_UNIT(METRICS_TAG, KEY_FREE_HEAP, "Bytes");

    /* CPU frequency in MHz */
    esp_diag_metrics_register(METRICS_TAG, KEY_CPU_FREQ,
                              "CPU Frequency", "cpu", ESP_DIAG_DATA_TYPE_INT);
    DIAG_METRICS_ADD_UNIT(METRICS_TAG, KEY_CPU_FREQ, "MHz");

    /* Wi-Fi RSSI in dBm */
    esp_diag_metrics_register(METRICS_TAG, KEY_WIFI_RSSI,
                              "Wi-Fi RSSI", "wifi", ESP_DIAG_DATA_TYPE_INT);
    DIAG_METRICS_ADD_UNIT(METRICS_TAG, KEY_WIFI_RSSI, "dBm");

    /* Uptime in seconds */
    esp_diag_metrics_register(METRICS_TAG, KEY_UPTIME_SEC,
                              "Uptime", "system", ESP_DIAG_DATA_TYPE_UINT);
    DIAG_METRICS_ADD_UNIT(METRICS_TAG, KEY_UPTIME_SEC, "s");

    /* Light Brightness (0 - 100%) */
    esp_diag_metrics_register(METRICS_TAG, KEY_BRIGHTNESS,
                              "Brightness", "light", ESP_DIAG_DATA_TYPE_INT);
    DIAG_METRICS_ADD_UNIT(METRICS_TAG, KEY_BRIGHTNESS, "%");

    ESP_LOGI(TAG, "Custom metrics registered: pm_mode, free_heap, cpu_freq, wifi_rssi, uptime_s, brightness");
}

/**
 * @brief Register all custom variables for the ESP Insights dashboard.
 */
static void register_custom_variables(void)
{
    /* Device power state: "ON" / "OFF" */
    esp_diag_variable_register(VAR_TAG, KEY_DEV_POWER,
                               "Device Power", "light", ESP_DIAG_DATA_TYPE_STR);

    /* Device mode (detailed text showing PM state) */
    esp_diag_variable_register(VAR_TAG, KEY_DEV_MODE,
                               "Operating Mode", "power", ESP_DIAG_DATA_TYPE_STR);

    /* Current color name */
    esp_diag_variable_register(VAR_TAG, KEY_COLOR_NAME,
                               "Color Name", "light", ESP_DIAG_DATA_TYPE_STR);

    /* Rainbow mode */
    esp_diag_variable_register(VAR_TAG, KEY_RAINBOW,
                               "Rainbow Mode", "light", ESP_DIAG_DATA_TYPE_STR);

    /* Firmware version */
    esp_diag_variable_register(VAR_TAG, KEY_FW_VERSION,
                               "Firmware Version", "system", ESP_DIAG_DATA_TYPE_STR);

    /* Wi-Fi Power Save mode */
    esp_diag_variable_register(VAR_TAG, KEY_WIFI_PS,
                               "Wi-Fi Sleep Mode", "wifi", ESP_DIAG_DATA_TYPE_STR);

    ESP_LOGI(TAG, "Custom variables registered: dev_power, dev_mode, color_name, rainbow, fw_ver, wifi_ps");
}

/**
 * @brief Report all custom metrics and variables to ESP Insights storage
 * and flush them to the cloud via esp_insights_send_data().
 */
static void diag_report_cb(void *arg)
{
    /* ========= METRICS ========= */

    /* 1. PM Mode: 1 = Active, 0 = Light Sleep */
    int pm_mode = app_driver_get_state() ? 1 : 0;
    DIAG_METRICS_ADD_INT(METRICS_TAG, KEY_PM_MODE, pm_mode);

    /* 2. Free heap */
    uint32_t free_heap = (uint32_t)esp_get_free_heap_size();
    DIAG_METRICS_ADD_UINT(METRICS_TAG, KEY_FREE_HEAP, free_heap);

    /* 3. CPU frequency (Hz -> MHz) */
    int cpu_freq = esp_clk_cpu_freq() / 1000000;
    DIAG_METRICS_ADD_INT(METRICS_TAG, KEY_CPU_FREQ, cpu_freq);

    /* 4. Wi-Fi RSSI */
    wifi_ap_record_t ap_info;
    int rssi = -100;
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
        rssi = ap_info.rssi;
    }
    DIAG_METRICS_ADD_INT(METRICS_TAG, KEY_WIFI_RSSI, rssi);

    /* 5. Uptime */
    uint32_t uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    DIAG_METRICS_ADD_UINT(METRICS_TAG, KEY_UPTIME_SEC, uptime_sec);

    /* 6. Brightness */
    int bri = (int)app_driver_get_brightness();
    DIAG_METRICS_ADD_INT(METRICS_TAG, KEY_BRIGHTNESS, bri);

    /* ========= VARIABLES ========= */

    /* Device Power */
    DIAG_VARIABLE_ADD_STR(VAR_TAG, KEY_DEV_POWER,
                          app_driver_get_state() ? "ON" : "OFF");

    /* Operating Mode (detailed status) */
    const char *mode_str;
    if (app_driver_get_state()) {
        mode_str = "Active (Light ON, Lock: ESP_PM_APB_FREQ_MAX, 80-160MHz)";
    } else {
        mode_str = "Light Sleep (Light OFF, Lock: RELEASED, ~2.24mA)";
    }
    DIAG_VARIABLE_ADD_STR(VAR_TAG, KEY_DEV_MODE, mode_str);

    /* Color name */
    DIAG_VARIABLE_ADD_STR(VAR_TAG, KEY_COLOR_NAME,
                          app_driver_get_color_name());

    /* Rainbow mode */
    DIAG_VARIABLE_ADD_STR(VAR_TAG, KEY_RAINBOW,
                          app_driver_is_rainbow() ? "BAT (Active)" : "TAT (Inactive)");

    /* Wi-Fi PS */
    DIAG_VARIABLE_ADD_STR(VAR_TAG, KEY_WIFI_PS,
                          "WIFI_PS_MAX_MODEM (DTIM=3)");

    ESP_LOGI(TAG, "[Insights Diag] PM=%d (%s) | Heap=%lu B | CPU=%d MHz | RSSI=%d dBm | Bri=%d%%",
             pm_mode, pm_mode ? "ACTIVE" : "LIGHT_SLEEP",
             (unsigned long)free_heap, cpu_freq, rssi, bri);

    /* Push collected diagnostic metrics/variables to cloud immediately */
    esp_insights_send_data();
}

/**
 * @brief Start the periodic diagnostics reporting timer.
 */
static esp_err_t start_diag_report_timer(void)
{
    esp_timer_create_args_t timer_args = {
        .callback = diag_report_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "diag_report",
    };
    esp_err_t err = esp_timer_create(&timer_args, &s_diag_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create diag report timer: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_timer_start_periodic(s_diag_timer, DIAG_REPORT_INTERVAL_SEC * 1000000ULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start diag report timer: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Diagnostics report timer started (interval: %d seconds)", DIAG_REPORT_INTERVAL_SEC);
    return ESP_OK;
}

esp_err_t app_insights_enable(void)
{
    ESP_LOGI(TAG, "=========================================================");
    ESP_LOGI(TAG, " ESP Insights Remote Monitoring & Diagnostics (Ch.15)     ");
    ESP_LOGI(TAG, "=========================================================");

    /* 1. Ensure default event loop is created */
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Default event loop creation failed: %s", esp_err_to_name(err));
        return err;
    }

    /* 2. Configure Insights to share RainMaker MQTT transport */
    esp_insights_mqtt_config_t mqtt_config = {
        .publish = esp_rmaker_mqtt_publish,
        .subscribe = esp_rmaker_mqtt_subscribe,
    };
    err = esp_insights_mqtt_setup(&mqtt_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_insights_mqtt_setup failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Register RainMaker MQTT publish/deleted event handler */
    esp_event_handler_register(RMAKER_COMMON_EVENT, ESP_EVENT_ANY_ID,
                               rmaker_common_event_handler, NULL);

    /* 3. Configure Insights Agent with log levels (ERROR | WARNING | EVENT) */
    char *node_id = esp_rmaker_get_node_id();
    esp_insights_config_t config = {
        .log_type = APP_INSIGHTS_LOG_TYPE,
        .node_id = node_id,
        .alloc_ext_ram = true,
    };

    err = esp_insights_enable(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_insights_enable failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Enable remote command response (e.g. diagnostics commands from dashboard) */
    esp_insights_cmd_resp_enable();

    /* 4. Register custom metrics (line chart on dashboard: pm_mode, heap, cpu, rssi, etc.) */
    register_custom_metrics();

    /* 5. Register custom variables (table on dashboard: power state, mode, color, etc.) */
    register_custom_variables();

    /* 6. Report firmware version variable (one-time) */
    esp_app_desc_t app_info;
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running && esp_ota_get_partition_description(running, &app_info) == ESP_OK) {
        DIAG_VARIABLE_ADD_STR(VAR_TAG, KEY_FW_VERSION, app_info.version);
    }

    /* 7. Start periodic diagnostics reporting timer */
    start_diag_report_timer();

    ESP_LOGI(TAG, "=========================================================");
    ESP_LOGI(TAG, " ESP Insights ENABLED [Logs: ERROR|WARNING|EVENT]");
    ESP_LOGI(TAG, " Custom Metrics: pm_mode (0=Sleep, 1=Active), free_heap,");
    ESP_LOGI(TAG, "                 cpu_freq, wifi_rssi, uptime_s, brightness");
    ESP_LOGI(TAG, " Custom Variables: dev_power, dev_mode, color_name,");
    ESP_LOGI(TAG, "                   rainbow, fw_ver, wifi_ps");
    ESP_LOGI(TAG, " Report Interval: %d seconds", DIAG_REPORT_INTERVAL_SEC);
    ESP_LOGI(TAG, "=========================================================");
    return ESP_OK;
}

void app_insights_report_now(void)
{
    diag_report_cb(NULL);
}

#else /* !CONFIG_ESP_INSIGHTS_ENABLED */

#define TAG "app_insights"

esp_err_t app_insights_enable(void)
{
    ESP_LOGW(TAG, "CONFIG_ESP_INSIGHTS_ENABLED is disabled. Insights not activated.");
    return ESP_OK;
}

void app_insights_report_now(void)
{
    ESP_LOGW(TAG, "Insights disabled, cannot report.");
}

#endif /* CONFIG_ESP_INSIGHTS_ENABLED */
