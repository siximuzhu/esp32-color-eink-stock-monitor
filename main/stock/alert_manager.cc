#include "alert_manager.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "beeper.h"
#include "board_power_bsp.h"
#include "config.h"

namespace stock {

static const char* kTag = "StockAlert";

// LED = GPIO_NUM_3（与 board_power_bsp 的 PowerLedTask 一致）
static constexpr gpio_num_t kLedGpio = GPIO_NUM_3;

void AlertManager::Init(BoardPowerBsp* power, Beeper* beeper) {
    power_ = power;
    beeper_ = beeper;
    ConfigureLedGpio();
    if (power_) {
        power_->SetLedMode(BoardPowerBsp::LedMode::HoldOff);
    }
}

void AlertManager::ConfigureLedGpio() {
    if (led_gpio_ready_) return;
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << kLedGpio;
    cfg.mode = GPIO_MODE_OUTPUT;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&cfg);
    gpio_hold_dis(kLedGpio);
    gpio_set_level(kLedGpio, 1);  // 默认灭
    gpio_hold_en(kLedGpio);
    led_gpio_ready_ = true;
}

void AlertManager::SetLedOn(bool on) {
    gpio_hold_dis(kLedGpio);
    gpio_set_level(kLedGpio, on ? 0 : 1);
    gpio_hold_en(kLedGpio);
}

void AlertManager::BlinkLedTick() {
    SetLedOn(true);
    vTaskDelay(pdMS_TO_TICKS(300));
    SetLedOn(false);
}

void AlertManager::UpdatePrice(int index, const StockConfig& cfg, float price) {
    if (index < 0 || index >= kMaxStocks) return;
    if (price <= 0.0f) return;  // 无效价格不参与告警判定

    bool now_in_zone = false;
    if (cfg.HasUpAlert() && price >= cfg.up_alert) {
        now_in_zone = true;
    }
    if (cfg.HasDownAlert() && price <= cfg.down_alert) {
        now_in_zone = true;
    }

    StockAlertState& st = states_[index];

    // 防重复抖动：仅当价格从区间外进入区间时触发一次；
    // 价格停留在区间内不会重复触发；脱离区间后再次进入才再次触发
    if (now_in_zone && !st.in_zone) {
        st.alerted = true;
        if (!alert_active_) {
            StartAlert();
        }
        ESP_LOGI(kTag, "Alert triggered: stock[%d] price=%.2f", index, price);
    } else if (!now_in_zone) {
        st.alerted = false;
    }

    st.in_zone = now_in_zone;
}

bool AlertManager::IsStockAlerting(int index) const {
    if (index < 0 || index >= kMaxStocks) return false;
    return states_[index].alerted;
}

void AlertManager::StartAlert() {
    if (alert_active_) return;
    alert_active_ = true;
    alert_start_us_ = esp_timer_get_time();

    // 蜂鸣器"滴滴"两声（静音状态由低电压保护等控制，这里不强制取消）
    if (beeper_) {
        beeper_->BeepTwice();
    }
    // 进入手动 LED 模式：告警闪烁由轻睡眠循环控制
    if (power_) {
        power_->SetLedMode(BoardPowerBsp::LedMode::Manual);
    }
    ESP_LOGI(kTag, "Alert started");
}

void AlertManager::ClearAlert() {
    alert_active_ = false;
    for (int i = 0; i < kMaxStocks; ++i) {
        // 保持 in_zone 状态：价格仍处于区间内时不重复触发
        states_[i].alerted = false;
    }
    // 停止 LED 闪烁
    SetLedOn(false);
    if (power_) {
        power_->SetLedMode(BoardPowerBsp::LedMode::HoldOff);
    }
    ESP_LOGI(kTag, "Alert cleared");
}

bool AlertManager::IsTimeout() const {
    if (!alert_active_) return false;
    return (esp_timer_get_time() - alert_start_us_) >= kAlertTimeoutUs;
}

}  // namespace stock
