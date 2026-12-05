/*
   ESP32-C3 Smart Light - WS2812 LED Strip & Button Driver (ESP RainMaker)
   Supports:
   - 1-click: Cycle through 10 colors
   - 2-click: Toggle Power ON / OFF
   - 3-click: Toggle Rainbow Wave Mode
   - Long press: Continuous smooth dimming (0% - 100%)
   - GPIO 6 Button: Single click -> Wi-Fi Reset; Long press -> Factory Reset
   - Full RainMaker Cloud synchronization (Power, Brightness, Hue, Saturation)
*/

#include "esp_log.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "iot_button.h"
#include "light_driver.h"
#include <esp_rmaker_utils.h>

#if __has_include("board_esp32c3_devkitc.h")
#include "board_esp32c3_devkitc.h"
#else
#include DEVELOPMENT_BOARD
#endif
#include "app_priv.h"
#include <esp_diagnostics.h>

#define TAG "app_driver"

#define REBOOT_DELAY 2

/* -------------------------------------------------------------------------
 * Color Presets Definition for Single Click Color Switching
 * ---------------------------------------------------------------------- */
typedef struct {
  const char *name;
  uint8_t r;
  uint8_t g;
  uint8_t b;
} color_preset_t;

static const color_preset_t COLOR_PALETTE[] = {
    {"Trắng sáng (White)", 255, 255, 255}, {"Đỏ (Red)", 255, 0, 0},
    {"Xanh lá (Green)", 0, 255, 0},        {"Xanh dương (Blue)", 0, 0, 255},
    {"Vàng (Yellow)", 255, 230, 0},        {"Tím (Purple)", 200, 0, 255},
    {"Xanh lơ (Cyan)", 0, 255, 255},       {"Cam (Orange)", 255, 100, 0},
    {"Hồng (Pink)", 255, 105, 180},        {"Trắng ấm (Warm)", 255, 160, 50},
};
#define COLOR_PALETTE_SIZE (sizeof(COLOR_PALETTE) / sizeof(COLOR_PALETTE[0]))

/* -------------------------------------------------------------------------
 * State Variables
 * ---------------------------------------------------------------------- */
static bool g_output_state = true;
static bool g_rainbow_active = false;
static int g_color_index = 0; /* Index in COLOR_PALETTE (starts at White) */
static int g_current_brightness = 100; /* Current brightness level (0 - 100%) */
static int g_saved_brightness = 100; /* Saved brightness for turning back ON */
static int g_dim_direction = -1;     /* -1 = dimming down, +1 = dimming up */
static bool g_is_long_pressing = false; /* Flag for long-press dimming */
static int g_hold_tick_counter = 0;     /* Counter to throttle dimming speed */
static bool g_use_hsv_color =
    false; /* True if active color comes from Hue/Sat (phone app) */
static uint16_t g_current_hue = 180;       /* Current Hue (0 - 360) */
static uint8_t g_current_saturation = 100; /* Current Saturation (0 - 100%) */

#define DIM_STEP_TICKS 8
#define DIM_STEP_PERCENT 2

/* -------------------------------------------------------------------------
 * Color Conversion Helpers (HSV <-> RGB)
 * ---------------------------------------------------------------------- */
static void hsv2rgb(uint16_t h, uint8_t s, uint8_t v, uint8_t *r, uint8_t *g,
                    uint8_t *b) {
  if (s == 0) {
    uint8_t val = (uint8_t)(((uint32_t)v * 255) / 100);
    *r = val;
    *g = val;
    *b = val;
    return;
  }

  float h_f = (float)(h % 360) / 60.0f;
  int i = (int)h_f;
  float f = h_f - (float)i;
  float s_f = (float)s / 100.0f;
  float v_f = (float)v / 100.0f;

  float p = v_f * (1.0f - s_f);
  float q = v_f * (1.0f - s_f * f);
  float t = v_f * (1.0f - s_f * (1.0f - f));

  float r_f = 0, g_f = 0, b_f = 0;
  switch (i) {
  case 0:
    r_f = v_f;
    g_f = t;
    b_f = p;
    break;
  case 1:
    r_f = q;
    g_f = v_f;
    b_f = p;
    break;
  case 2:
    r_f = p;
    g_f = v_f;
    b_f = t;
    break;
  case 3:
    r_f = p;
    g_f = q;
    b_f = v_f;
    break;
  case 4:
    r_f = t;
    g_f = p;
    b_f = v_f;
    break;
  default:
    r_f = v_f;
    g_f = p;
    b_f = q;
    break;
  }

  *r = (uint8_t)(r_f * 255.0f + 0.5f);
  *g = (uint8_t)(g_f * 255.0f + 0.5f);
  *b = (uint8_t)(b_f * 255.0f + 0.5f);
}

static void rgb2hsv(uint8_t r, uint8_t g, uint8_t b, uint16_t *h, uint8_t *s,
                    uint8_t *v) {
  float r_f = (float)r / 255.0f;
  float g_f = (float)g / 255.0f;
  float b_f = (float)b / 255.0f;

  float c_max = r_f > g_f ? (r_f > b_f ? r_f : b_f) : (g_f > b_f ? g_f : b_f);
  float c_min = r_f < g_f ? (r_f < b_f ? r_f : b_f) : (g_f < b_f ? g_f : b_f);
  float delta = c_max - c_min;

  if (h) {
    if (delta == 0.0f) {
      *h = 0;
    } else if (c_max == r_f) {
      float hue_val = 60.0f * (fmodf(((g_f - b_f) / delta), 6.0f));
      if (hue_val < 0.0f)
        hue_val += 360.0f;
      *h = (uint16_t)hue_val;
    } else if (c_max == g_f) {
      *h = (uint16_t)(60.0f * (((b_f - r_f) / delta) + 2.0f));
    } else {
      *h = (uint16_t)(60.0f * (((r_f - g_f) / delta) + 4.0f));
    }
  }
  if (s) {
    *s = (c_max == 0.0f) ? 0 : (uint8_t)((delta / c_max) * 100.0f + 0.5f);
  }
  if (v) {
    *v = (uint8_t)(c_max * 100.0f + 0.5f);
  }
}

/* -------------------------------------------------------------------------
 * Helper: Apply current color and brightness to WS2812 strip
 * ---------------------------------------------------------------------- */
static void apply_current_color(void) {
  if (!g_output_state || g_current_brightness <= 0) {
    light_driver_set_switch(false);
    return;
  }
  light_driver_set_switch(true);

  uint8_t r = 0, g = 0, b = 0;
  if (g_use_hsv_color) {
    hsv2rgb(g_current_hue, g_current_saturation, (uint8_t)g_current_brightness,
            &r, &g, &b);
  } else {
    r = (uint8_t)(((uint32_t)COLOR_PALETTE[g_color_index].r *
                   g_current_brightness) /
                  100);
    g = (uint8_t)(((uint32_t)COLOR_PALETTE[g_color_index].g *
                   g_current_brightness) /
                  100);
    b = (uint8_t)(((uint32_t)COLOR_PALETTE[g_color_index].b *
                   g_current_brightness) /
                  100);
  }
  light_driver_set_rgb(r, g, b);
}

/* -------------------------------------------------------------------------
 * Public APIs
 * ---------------------------------------------------------------------- */
int app_driver_set_brightness(uint8_t brightness) {
  g_current_brightness = brightness;
  if (brightness == 0) {
    bool was_on = g_output_state;
    g_output_state = false;
    if (g_rainbow_active) {
      light_driver_rainbow_stop();
      g_rainbow_active = false;
    }
    light_driver_set_switch(false);
    if (was_on) {
      app_pm_lock_release();
    }
    ESP_LOGI(TAG, "Light OFF (Brightness: 0%%) -> PM Lock Released");
  } else {
    g_saved_brightness = brightness;
    bool was_off = !g_output_state;
    g_output_state = true;
    if (was_off) {
      app_pm_lock_acquire();
    }
    if (g_rainbow_active) {
      light_driver_set_switch(true);
      light_driver_set_brightness(brightness);
      ESP_LOGI(TAG, "Rainbow Brightness: %d%%", brightness);
    } else {
      apply_current_color();
      ESP_LOGI(TAG, "Light ON [Màu: %s, Độ sáng: %d%%]",
               COLOR_PALETTE[g_color_index].name, brightness);
    }
  }
  return ESP_OK;
}

uint8_t app_driver_get_brightness(void) {
  return (uint8_t)g_current_brightness;
}

const char *app_driver_get_color_name(void) {
  if (g_rainbow_active) {
    return "Cầu vồng (Rainbow)";
  }
  if (g_use_hsv_color) {
    if (g_current_saturation < 15)
      return "Trắng (White)";
    uint16_t h = g_current_hue % 360;
    if (h < 15 || h >= 345)
      return "Đỏ (Red)";
    if (h < 45)
      return "Cam (Orange)";
    if (h < 75)
      return "Vàng (Yellow)";
    if (h < 165)
      return "Xanh lá (Green)";
    if (h < 195)
      return "Xanh lơ (Cyan)";
    if (h < 270)
      return "Xanh dương (Blue)";
    if (h < 315)
      return "Tím (Purple)";
    return "Hồng (Pink)";
  }
  return COLOR_PALETTE[g_color_index].name;
}

uint16_t app_driver_get_hue(void) { return g_current_hue; }

uint8_t app_driver_get_saturation(void) { return g_current_saturation; }

int app_driver_get_color_index(void) { return g_color_index; }

void app_driver_set_color_idx(int idx) {
  if (idx < 0)
    idx = 0;
  if (idx >= (int)COLOR_PALETTE_SIZE)
    idx = (int)COLOR_PALETTE_SIZE - 1;
  g_color_index = idx;
  g_use_hsv_color = false;
  rgb2hsv(COLOR_PALETTE[g_color_index].r, COLOR_PALETTE[g_color_index].g,
          COLOR_PALETTE[g_color_index].b, &g_current_hue, &g_current_saturation,
          NULL);
  g_rainbow_active = false;
  light_driver_rainbow_stop();
  bool was_off = !g_output_state;
  g_output_state = true;
  if (was_off) {
    app_pm_lock_acquire();
  }
  if (g_current_brightness == 0) {
    g_current_brightness = g_saved_brightness > 0 ? g_saved_brightness : 100;
  }
  apply_current_color();
  ESP_LOGI(TAG, "Set color: %s (Index: %d, Hue: %d, Sat: %d%%)",
           COLOR_PALETTE[g_color_index].name, g_color_index, g_current_hue,
           g_current_saturation);
  app_driver_report_to_rainmaker();
}

void app_driver_cycle_color(void) {
  if (g_rainbow_active) {
    light_driver_rainbow_stop();
    g_rainbow_active = false;
    ESP_LOGI(TAG, "Tắt Rainbow -> Chuyển sang màu đơn");
  }

  g_color_index = (g_color_index + 1) % COLOR_PALETTE_SIZE;
  g_use_hsv_color = false;
  rgb2hsv(COLOR_PALETTE[g_color_index].r, COLOR_PALETTE[g_color_index].g,
          COLOR_PALETTE[g_color_index].b, &g_current_hue, &g_current_saturation,
          NULL);
  bool was_off = !g_output_state;
  g_output_state = true;
  if (was_off) {
    app_pm_lock_acquire();
  }
  if (g_current_brightness == 0) {
    g_current_brightness = g_saved_brightness > 0 ? g_saved_brightness : 100;
  }
  apply_current_color();
  ESP_LOGI(TAG, "[1-Click] Đổi sang màu: %s (%d/%d, Hue: %d, Sat: %d%%)",
           COLOR_PALETTE[g_color_index].name, g_color_index + 1,
           (int)COLOR_PALETTE_SIZE, g_current_hue, g_current_saturation);
  app_driver_report_to_rainmaker();
}

void app_driver_toggle_state(void) {
  app_driver_set_state(!g_output_state);
  ESP_LOGI(TAG, "[2-Click] Đã đổi trạng thái đèn sang: %s",
           g_output_state ? "BẬT (ON)" : "TẮT (OFF)");
  app_driver_report_to_rainmaker();
}

static void toggle_rainbow_mode(void) {
  g_rainbow_active = !g_rainbow_active;
  if (g_rainbow_active) {
    bool was_off = !g_output_state;
    g_output_state = true;
    if (was_off) {
      app_pm_lock_acquire();
    }
    if (g_current_brightness == 0) {
      g_current_brightness = g_saved_brightness > 0 ? g_saved_brightness : 100;
    }
    light_driver_set_switch(true);
    light_driver_rainbow_start(LIGHT_FADE_PERIOD_MS);
    light_driver_set_brightness((uint8_t)g_current_brightness);
    ESP_LOGI(TAG, "[3-Click] BẬT chế độ Sóng cầu vồng (Rainbow Mode ENABLED)!");
  } else {
    light_driver_rainbow_stop();
    apply_current_color();
    ESP_LOGI(TAG, "[3-Click] TẮT Rainbow -> Trở về màu [%s]",
             COLOR_PALETTE[g_color_index].name);
  }
  app_driver_report_to_rainmaker();
}

esp_err_t app_driver_set_rainbow(bool enable) {
  if (g_rainbow_active != enable) {
    toggle_rainbow_mode();
  }
  return ESP_OK;
}

esp_err_t app_driver_toggle_rainbow(void) {
  toggle_rainbow_mode();
  return ESP_OK;
}

bool app_driver_is_rainbow(void) { return g_rainbow_active; }

/* -------------------------------------------------------------------------
 * Button Callbacks on GPIO 9
 * ---------------------------------------------------------------------- */
static void single_click_btn_cb(void *arg) {
  if (!g_output_state) {
    app_driver_set_state(true);
    ESP_LOGI(TAG, "[1-Click] Đèn đang TẮT -> BẬT đèn lên màu [%s]",
             COLOR_PALETTE[g_color_index].name);
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("BUTTON", "Nut bam [1-Click]: BAT den -> Mau [%s]", COLOR_PALETTE[g_color_index].name);
#endif
    app_driver_report_to_rainmaker();
  } else {
    app_driver_cycle_color();
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("BUTTON", "Nut bam [1-Click]: Doi mau sang [%s]", COLOR_PALETTE[g_color_index].name);
#endif
  }
}

static void double_click_btn_cb(void *arg) {
  app_driver_toggle_state();
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
  ESP_DIAG_EVENT("BUTTON", "Nut bam [2-Click]: Chuyen trang thai den sang %s (Mode: %s)",
                 g_output_state ? "BAT" : "TAT",
                 g_output_state ? "Active (APB 80MHz)" : "Light Sleep (~2.24mA)");
#endif
}

static void repeat_click_btn_cb(void *arg) {
  button_handle_t btn = (button_handle_t)arg;
  uint8_t count = iot_button_get_repeat(btn);
  if (count == 3) {
    toggle_rainbow_mode();
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("BUTTON", "Nut bam [3-Click]: Song cau vong Rainbow = %s",
                   g_rainbow_active ? "BAT" : "TAT");
#endif
  }
}

static void long_press_start_btn_cb(void *arg) {
  g_is_long_pressing = true;
  g_hold_tick_counter = 0;
  if (!g_output_state) {
    g_output_state = true;
    app_pm_lock_acquire();
    g_current_brightness = 0;
    g_dim_direction = 1;
    ESP_LOGI(TAG, "Bắt đầu Dimming từ 0%% (TĂNG)");
  } else {
    ESP_LOGI(TAG, "Bắt đầu Dimming từ %d%% (%s)",
             g_current_brightness, g_dim_direction > 0 ? "TĂNG" : "GIẢM");
  }
}

static void long_press_hold_btn_cb(void *arg) {
  if (!g_is_long_pressing)
    return;

  g_hold_tick_counter++;
  if (g_hold_tick_counter < DIM_STEP_TICKS) {
    return;
  }
  g_hold_tick_counter = 0;

  int new_bri = g_current_brightness + (g_dim_direction * DIM_STEP_PERCENT);
  if (new_bri >= 100) {
    new_bri = 100;
    g_dim_direction = -1;
  } else if (new_bri <= 0) {
    new_bri = 0;
    g_dim_direction = 1;
  }
  g_current_brightness = new_bri;
  g_saved_brightness = new_bri;

  if (g_rainbow_active) {
    light_driver_set_brightness((uint8_t)g_current_brightness);
  } else {
    if (g_current_brightness == 0) {
      light_driver_set_switch(false);
      app_pm_lock_release();
    } else {
      if (!g_output_state) {
        g_output_state = true;
        app_pm_lock_acquire();
      }
      apply_current_color();
    }
  }

  if (g_current_brightness % 10 == 0) {
    ESP_LOGI(TAG, "Dimming [%s]: %d%% [%s]",
             COLOR_PALETTE[g_color_index].name,
             g_current_brightness, g_dim_direction > 0 ? "TĂNG" : "GIẢM");
  }
}

static void button_press_up_btn_cb(void *arg) {
  if (g_is_long_pressing) {
    g_is_long_pressing = false;
    g_dim_direction = -g_dim_direction;
    if (g_current_brightness > 0) {
      g_saved_brightness = g_current_brightness;
      g_output_state = true;
      app_pm_lock_acquire();
    } else {
      g_output_state = false;
      app_pm_lock_release();
    }
    ESP_LOGI(TAG, "Thả nút -> Đã khóa độ sáng: %d%% cho màu [%s] (Lần giữ tiếp theo sẽ %s)",
             g_current_brightness, COLOR_PALETTE[g_color_index].name,
             g_dim_direction > 0 ? "TĂNG" : "GIẢM");
#ifdef CONFIG_ESP_INSIGHTS_ENABLED
    ESP_DIAG_EVENT("BUTTON", "Nut bam [Giu lau]: Khoa do sang = %d%% cho mau [%s]",
                   g_current_brightness, COLOR_PALETTE[g_color_index].name);
#endif
    app_driver_report_to_rainmaker();
  }
}

/* -------------------------------------------------------------------------
 * Reset Button Callbacks on GPIO 6
 * ---------------------------------------------------------------------- */
#ifdef RESET_BUTTON_GPIO
static void reset_wifi_btn_cb(void *arg) {
  ESP_LOGW(TAG,
           "****************************************************************");
  ESP_LOGW(TAG,
           "** NÚT RESET (GPIO %d) CLICK: RESET WI-FI PROVISIONING...     **",
           RESET_BUTTON_GPIO);
  ESP_LOGW(TAG,
           "****************************************************************");
  esp_rmaker_wifi_reset(0, REBOOT_DELAY);
}

static void factory_reset_btn_cb(void *arg) {
  ESP_LOGW(TAG,
           "****************************************************************");
  ESP_LOGW(TAG,
           "** NÚT RESET (GPIO %d) GIỮ LÂU: FACTORY RESET TOÀN BỘ CHIP... **",
           RESET_BUTTON_GPIO);
  ESP_LOGW(TAG,
           "****************************************************************");
  esp_rmaker_factory_reset(0, REBOOT_DELAY);
}
#endif

/* -------------------------------------------------------------------------
 * RainMaker Specific APIs
 * ---------------------------------------------------------------------- */
int IRAM_ATTR app_driver_set_state(bool state) {
  if (g_output_state != state) {
    g_output_state = state;
    if (g_output_state) {
      app_pm_lock_acquire();
      if (g_saved_brightness <= 0) {
        g_saved_brightness = 100;
      }
      g_current_brightness = g_saved_brightness;
      if (g_rainbow_active) {
        light_driver_set_switch(true);
        light_driver_rainbow_start(LIGHT_FADE_PERIOD_MS);
        light_driver_set_brightness((uint8_t)g_current_brightness);
      } else {
        apply_current_color();
      }
    } else {
      if (g_rainbow_active) {
        light_driver_rainbow_stop();
      }
      light_driver_set_switch(false);
      app_pm_lock_release();
    }
  }
  return ESP_OK;
}

bool app_driver_get_state(void) { return g_output_state; }

esp_err_t app_light_set_power(bool power) {
  return app_driver_set_state(power);
}

esp_err_t app_light_set_brightness(uint16_t brightness) {
  if (brightness > 100)
    brightness = 100;
  return app_driver_set_brightness((uint8_t)brightness);
}

esp_err_t app_light_set_hue(uint16_t hue) {
  if (hue > 360)
    hue = 360;
  if (g_rainbow_active) {
    light_driver_rainbow_stop();
    g_rainbow_active = false;
  }
  g_current_hue = hue;
  /* If saturation was 0 (e.g. from White preset), bump to 100 so user gets
   * vibrant color */
  if (g_current_saturation < 10) {
    g_current_saturation = 100;
  }
  g_use_hsv_color = true;
  bool was_off = !g_output_state;
  g_output_state = true;
  if (was_off) {
    app_pm_lock_acquire();
  }
  if (g_current_brightness <= 0) {
    g_current_brightness = g_saved_brightness > 0 ? g_saved_brightness : 100;
  }
  apply_current_color();
  ESP_LOGI(TAG, "Đã cập nhật Hue: %d [Sat: %d%%, Bri: %d%%, Màu: %s]",
           g_current_hue, g_current_saturation, g_current_brightness,
           app_driver_get_color_name());
  return ESP_OK;
}

esp_err_t app_light_set_saturation(uint16_t saturation) {
  if (saturation > 100)
    saturation = 100;
  if (g_rainbow_active) {
    light_driver_rainbow_stop();
    g_rainbow_active = false;
  }
  g_current_saturation = (uint8_t)saturation;
  g_use_hsv_color = true;
  bool was_off = !g_output_state;
  g_output_state = true;
  if (was_off) {
    app_pm_lock_acquire();
  }
  if (g_current_brightness <= 0) {
    g_current_brightness = g_saved_brightness > 0 ? g_saved_brightness : 100;
  }
  apply_current_color();
  ESP_LOGI(TAG, "Đã cập nhật Saturation: %d%% [Hue: %d, Bri: %d%%, Màu: %s]",
           g_current_saturation, g_current_hue, g_current_brightness,
           app_driver_get_color_name());
  return ESP_OK;
}

esp_err_t app_light_set(uint32_t hue, uint32_t saturation,
                        uint32_t brightness) {
  if (hue > 360)
    hue = 360;
  if (saturation > 100)
    saturation = 100;
  if (brightness > 100)
    brightness = 100;
  if (g_rainbow_active) {
    light_driver_rainbow_stop();
    g_rainbow_active = false;
  }
  g_current_hue = (uint16_t)hue;
  g_current_saturation = (uint8_t)saturation;
  g_current_brightness = (int)brightness;
  g_saved_brightness = (int)brightness;
  g_use_hsv_color = true;
  bool new_state = (brightness > 0);
  if (g_output_state != new_state) {
    g_output_state = new_state;
    if (new_state) {
      app_pm_lock_acquire();
    } else {
      app_pm_lock_release();
    }
  }
  apply_current_color();
  return ESP_OK;
}

/* -------------------------------------------------------------------------
 * Driver Initialization
 * ---------------------------------------------------------------------- */
void app_driver_init(void) {
  /* 1. Configure push button for Light Control on GPIO 9 */
  button_config_t btn_cfg = {
      .type = BUTTON_TYPE_GPIO,
      .gpio_button_config =
          {
              .gpio_num = LIGHT_BUTTON_GPIO,
              .active_level = LIGHT_BUTTON_ACTIVE_LEVEL,
          },
  };
  button_handle_t btn_handle = iot_button_create(&btn_cfg);
  if (btn_handle) {
    iot_button_register_cb(btn_handle, BUTTON_SINGLE_CLICK,
                           single_click_btn_cb);
    iot_button_register_cb(btn_handle, BUTTON_DOUBLE_CLICK,
                           double_click_btn_cb);
    iot_button_register_cb(btn_handle, BUTTON_PRESS_REPEAT,
                           repeat_click_btn_cb);
    iot_button_register_cb(btn_handle, BUTTON_LONG_PRESS_START,
                           long_press_start_btn_cb);
    iot_button_register_cb(btn_handle, BUTTON_LONG_PRESS_HOLD,
                           long_press_hold_btn_cb);
    iot_button_register_cb(btn_handle, BUTTON_PRESS_UP,
                           button_press_up_btn_cb);
    ESP_LOGI(TAG, "Light control button initialized on GPIO %d",
             LIGHT_BUTTON_GPIO);
  }

#ifdef RESET_BUTTON_GPIO
  /* 2. Configure Wi-Fi / Factory reset push button on GPIO 6 */
  button_config_t rst_btn_cfg = {
      .type = BUTTON_TYPE_GPIO,
      .gpio_button_config =
          {
              .gpio_num = RESET_BUTTON_GPIO,
              .active_level = RESET_BUTTON_ACTIVE_LEVEL,
          },
  };
  button_handle_t rst_btn_handle = iot_button_create(&rst_btn_cfg);
  if (rst_btn_handle) {
    iot_button_register_cb(rst_btn_handle, BUTTON_SINGLE_CLICK,
                           reset_wifi_btn_cb);
    iot_button_register_cb(rst_btn_handle, BUTTON_LONG_PRESS_START,
                           factory_reset_btn_cb);
    ESP_LOGI(TAG, "RainMaker reset button initialized on GPIO %d",
             RESET_BUTTON_GPIO);
  }
#endif

  /* 3. Initialize WS2812 Light Driver */
  light_driver_config_t driver_config = {
      .gpio_ws2812 = LIGHT_GPIO_WS2812,
      .led_num = LIGHT_WS2812_LED_NUM,
      .fade_period_ms = LIGHT_FADE_PERIOD_MS,
      .blink_period_ms = LIGHT_BLINK_PERIOD_MS,
  };
  ESP_ERROR_CHECK(light_driver_init(&driver_config));
  /* Acquire PM lock initially because light starts in ON state */
  app_pm_lock_acquire();
  apply_current_color();
  ESP_LOGI(TAG, "WS2812 driver initialized on GPIO %d (LED count: %d) with PM Lock",
           LIGHT_GPIO_WS2812, LIGHT_WS2812_LED_NUM);
}
