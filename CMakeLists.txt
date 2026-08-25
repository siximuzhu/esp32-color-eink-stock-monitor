# For more information about build system see
# https://docs.espressif.com/projects/esp-idf/en/latest/api-guides/build-system.html
# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "6.5.9")

# Local project components under main/components
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/main/components")

# 低功耗股票行情终端：仅构建所需组件及其传递依赖，
# 排除原有业务逻辑相关组件（esp_video / ml307 / opus / wifi-connect / bt / mqtt 等）
set(COMPONENTS
    main
    esp_lvgl_port
    lvgl__lvgl
    78__xiaozhi-fonts
    espressif__button
    espressif__esp_codec_dev
    esp_driver_i2s
    esp_adc
    esp_wifi
    esp_netif
    esp_event
    esp_http_client
    esp_http_server
    nvs_flash
    esp_lcd
    driver
    esp_timer
    esp_pm
    esp_psram
    spi_flash
    esp_partition
    app_update
    efuse
    lwip
    mbedtls
    esp-tls
    tcp_transport
    http_parser
    freertos
    esp_common
    esp_system
    log
)

# Add this line to disable the specific warning
add_compile_options(-Wno-missing-field-initializers)
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_CURRENT_LIST_DIR}/compat/cxx_math_compat.h>")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(xiaozhi)
