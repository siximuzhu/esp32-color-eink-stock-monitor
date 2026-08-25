#include "board_hw.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "board_power_bsp.h"
#include "boards/common/i2c_bus_lock.h"
#include "charge_status.h"
#include "config.h"
#include "custom_lcd_display.h"
#include "rtc_pcf8563.h"

namespace stock {

static const char* kTag = "StockBoardHw";

BoardHw::~BoardHw() {
    // 简单析构：电源/外设由系统深睡处理
}

bool BoardHw::Init() {
    InitPower();
    InitI2c();
    InitRtc();
    InitDisplay();
    return display_ != nullptr;
}

void BoardHw::InitPower() {
    charge_status_ = std::make_unique<ChargeStatus>();
    power_ = std::make_unique<BoardPowerBsp>(EPD_PWR_PIN,
                                             Audio_PWR_PIN,
                                             Audio_AMP_PIN,
                                             VBAT_PWR_PIN,
                                             charge_status_.get());
    power_->VbatPowerOn();
    power_->PowerAudioOn();
    power_->PowerEpdOn();
    // 等待 VBAT 电源稳定（与原板级初始化一致）
    for (int i = 0; i < 100; ++i) {
        if (gpio_get_level(VBAT_PWR_GPIO)) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    charge_status_->Init(CHARGE_DETECT_GPIO, CHARGE_FULL_GPIO, esp_timer_get_time() / 1000);
}

void BoardHw::InitI2c() {
    ScopedI2cBusLock bus_lock("StockBoardHw::InitI2c");
    if (!bus_lock.locked()) {
        ESP_LOGE(kTag, "I2C bus lock failed");
        return;
    }
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = static_cast<i2c_port_t>(I2C_NUM_0);
    cfg.sda_io_num = AUDIO_CODEC_I2C_SDA_PIN;
    cfg.scl_io_num = AUDIO_CODEC_I2C_SCL_PIN;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;
    cfg.intr_priority = 0;
    cfg.trans_queue_depth = 0;
    cfg.flags.enable_internal_pullup = 1;
    if (i2c_new_master_bus(&cfg, &i2c_bus_) != ESP_OK) {
        ESP_LOGE(kTag, "I2C master bus init failed");
        i2c_bus_ = nullptr;
    }
}

void BoardHw::InitRtc() {
    if (i2c_bus_ == nullptr) {
        ESP_LOGW(kTag, "RTC skipped: no I2C bus");
        return;
    }
    rtc_ = std::make_unique<RtcPcf8563>(i2c_bus_, RTC_I2C_ADDR);
    if (!rtc_->Init(RTC_INT_GPIO)) {
        ESP_LOGW(kTag, "RTC init failed");
    }
}

void BoardHw::InitDisplay() {
    custom_lcd_spi_t spi = {};
    spi.cs = EPD_CS_PIN;
    spi.dc = EPD_DC_PIN;
    spi.rst = EPD_RST_PIN;
    spi.busy = EPD_BUSY_PIN;
    spi.mosi = EPD_MOSI_PIN;
    spi.scl = EPD_SCK_PIN;
    spi.power = EPD_PWR_PIN;
    spi.spi_host = EPD_SPI_NUM;
#if CONFIG_ZECTRIX_EPD_PANEL_4COLOR_SSD2683
    spi.panel_type = EPD_PANEL_4COLOR_SSD2683;
#else
    spi.panel_type = EPD_PANEL_1BPP;
#endif
    spi.buffer_len = ((EXAMPLE_LCD_WIDTH * 2 + 7) / 8) * EXAMPLE_LCD_HEIGHT;

    // 与原板级一致：直接 new CustomLcdDisplay，panel_io/panel 传 nullptr。
    // skip_boot_display=true：股票终端自行控制刷新时机，跳过启动白屏刷新（避免每次
    // 唤醒先白刷 20s 擦屏导致非交易时段屏幕一直白，以及面板两次上电/复位的白屏诱因）。
    display_ = new CustomLcdDisplay(nullptr,
                                    nullptr,
                                    EXAMPLE_LCD_WIDTH,
                                    EXAMPLE_LCD_HEIGHT,
                                    DISPLAY_OFFSET_X,
                                    DISPLAY_OFFSET_Y,
                                    DISPLAY_MIRROR_X,
                                    DISPLAY_MIRROR_Y,
                                    DISPLAY_SWAP_XY,
                                    spi,
                                    true /* skip_boot_display */);
    width_ = EXAMPLE_LCD_WIDTH;
    height_ = EXAMPLE_LCD_HEIGHT;
}

void BoardHw::PowerEpdOn() {
    if (power_) power_->PowerEpdOn();
}
void BoardHw::PowerEpdOff() {
    if (power_) power_->PowerEpdOff();
}
void BoardHw::PowerAudioOn() {
    if (power_) power_->PowerAudioOn();
}
void BoardHw::PowerAudioOff() {
    if (power_) power_->PowerAudioOff();
}

}  // namespace stock
