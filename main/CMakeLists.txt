set(srcs "app_main.c"
         "app_driver.c"
         "app_pm.c"
         "app_insights.c")
set(include_dirs "include")
set(DEVELOPMENT_BOARD "board_esp32c3_devkitc.h")

idf_component_register(SRCS "${srcs}"
                       INCLUDE_DIRS "${include_dirs}"
                       REQUIRES esp_wifi nvs_flash esp_netif app_wifi app_storage light_driver button esp_rainmaker qrcode app_update esp_pm esp_hw_support esp_insights esp_diagnostics cbor esp_timer)

target_add_binary_data(${COMPONENT_TARGET} "server.crt" TEXT)

idf_build_set_property(COMPILE_DEFINITIONS "-DDEVELOPMENT_BOARD=\"${DEVELOPMENT_BOARD}\"" APPEND)
