set(SOURCES
    # ---- 低功耗股票行情终端（复用硬件驱动，新业务逻辑） ----
    "stock/stock_config.cc"
    "stock/board_hw.cc"
    "stock/epd_controller.cc"
    "stock/stock_ui.cc"
    "stock/stock_data.cc"
    "stock/network_service.cc"
    "stock/config_server.cc"
    "stock/battery.cc"
    "stock/beeper.cc"
    "stock/alert_manager.cc"
    "stock/scheduler.cc"
    "stock/stock_app.cc"

    "main.cc"
    "settings.cc"

    # 显示驱动基类链（4 色墨水屏 CustomLcdDisplay 依赖）
    "display/display.cc"
    "display/lcd_display.cc"
    "display/ui_page_registry.cc"
    "display/lvgl_display/lvgl_display.cc"
    "display/lvgl_display/lvgl_theme.cc"
    "display/lvgl_display/lvgl_font.cc"

    # 板级硬件驱动（复用）
    "boards/common/button.cc"
    "boards/common/i2c_bus_lock.cc"
    "boards/common/i2c_device.cc"
    "boards/zectrix-s3-epaper-4.2/board_power_bsp.cc"
    "boards/zectrix-s3-epaper-4.2/charge_status.cc"
    "boards/zectrix-s3-epaper-4.2/custom_lcd_display.cc"
    "boards/zectrix-s3-epaper-4.2/i2c_power_hook.cc"
    "boards/zectrix-s3-epaper-4.2/rtc_pcf8563.cc"

    # 通用支撑（显示驱动使用 sm_kick/sm_set_busy）
    "common/sleep_manager.cc"

    # rawdraw 帧缓冲绘制核心（不依赖 LVGL）
    "rawdraw/rawdraw.cc"

    # 音频编解码驱动（蜂鸣器"滴滴"两声复用 ES8311）
    "audio/audio_codec.cc"
    "audio/codecs/es8311_audio_codec.cc"
)

set(INCLUDE_DIRS
    "."
    "stock"
    "audio"
    "display"
    "display/lvgl_display"
    "boards/common"
    "boards/zectrix-s3-epaper-4.2"
    "rawdraw"
    "common"
)

idf_component_register(
    SRCS ${SOURCES}
    INCLUDE_DIRS ${INCLUDE_DIRS}
    REQUIRES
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

target_compile_definitions(
    ${COMPONENT_LIB}
    PRIVATE
    BOARD_TYPE=\"zectrix-s3-epaper-4.2\"
    BOARD_NAME=\"zectrix-s3-epaper-4.2\"
    BUILTIN_TEXT_FONT=SourceHanSansSC_Regular_slim
    BUILTIN_ICON_FONT=font_zectrix_16_1
    PROJECT_VER=\"6.5.9\"  # F5: Make version available to renderer code
)
