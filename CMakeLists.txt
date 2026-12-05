cmake_minimum_required(VERSION 3.16)

add_compile_options(-fdiagnostics-color=always)

if(NOT DEFINED RMAKER_PATH)
    if(DEFINED ENV{RAIMAKER_PATH})
        set(RMAKER_PATH $ENV{RAIMAKER_PATH})
    elseif(DEFINED ENV{RMAKER_PATH})
        set(RMAKER_PATH $ENV{RMAKER_PATH})
    else()
        set(RMAKER_PATH "${CMAKE_CURRENT_LIST_DIR}/../esp-rainmaker")
    endif()
endif()

set(RMAKER_COMPONENTS "${RMAKER_PATH}/components")
set(INSIGHTS_PATH "${CMAKE_CURRENT_LIST_DIR}/../esp-insights")
set(DEVICE_COMPONENTS "${CMAKE_CURRENT_LIST_DIR}/../components")

set(EXTRA_COMPONENT_DIRS ${DEVICE_COMPONENTS}/light_driver
                        ${DEVICE_COMPONENTS}/button
                        ${DEVICE_COMPONENTS}/app_storage
                        ${DEVICE_COMPONENTS}/app_wifi
                        ${DEVICE_COMPONENTS}/cbor
                        ${INSIGHTS_PATH}/components/esp_insights
                        ${INSIGHTS_PATH}/components/esp_diagnostics
                        ${INSIGHTS_PATH}/components/esp_diag_data_store
                        ${RMAKER_COMPONENTS}/esp_rainmaker
                        ${RMAKER_COMPONENTS}/esp_schedule
                        ${RMAKER_COMPONENTS}/esp_secure_cert_mgr
                        ${RMAKER_COMPONENTS}/json_generator
                        ${RMAKER_COMPONENTS}/json_parser
                        ${RMAKER_COMPONENTS}/qrcode
                        ${RMAKER_COMPONENTS}/rmaker_common
                        ${RMAKER_COMPONENTS}/rmaker_common/components
                        ${RMAKER_COMPONENTS}/mdns
                        ${RMAKER_COMPONENTS}/network_provisioning
                        ${RMAKER_COMPONENTS}/wifi_provisioning
                        ${RMAKER_COMPONENTS}/mqtt
                        ${RMAKER_COMPONENTS}/cjson
                        )

set(PROJECT_VER "1.0.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(7_insights)
