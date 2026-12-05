#ifndef __BOARD_ESP32C3_DEVKITC_H__
#define __BOARD_ESP32C3_DEVKITC_H__

#define LIGHT_BUTTON_GPIO          9
#define LIGHT_BUTTON_ACTIVE_LEVEL  0

#define RESET_BUTTON_GPIO          6
#define RESET_BUTTON_ACTIVE_LEVEL  0

/**
 * @brief WS2812 LED strip configuration
 */
#define LIGHT_GPIO_WS2812      8       /**< GPIO connected to WS2812 data-in */
#define LIGHT_WS2812_LED_NUM   8       /**< Number of WS2812 LEDs in the strip */
#define LIGHT_FADE_PERIOD_MS   100     /**< Time from current state to next state (ms) */
#define LIGHT_BLINK_PERIOD_MS  1500    /**< Period of blinking lights (ms) */

#endif /**< __BOARD_ESP32C3_DEVKITC_H__ */
