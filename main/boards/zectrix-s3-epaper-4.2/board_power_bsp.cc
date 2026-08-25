#include <stdio.h>
#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include "board_power_bsp.h"
#include "charge_status.h"

void BoardPowerBsp::PowerLedTask(void *arg) {
    auto* self = static_cast<BoardPowerBsp*>(arg);
    gpio_config_t gpio_conf = {};
    gpio_conf.intr_type     = GPIO_INTR_DISABLE;
    gpio_conf.mode          = GPIO_MODE_OUTPUT;
    gpio_conf.pin_bit_mask  = (0x1ULL << GPIO_NUM_3);
    gpio_conf.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    gpio_conf.pull_up_en    = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));
    for (;;) {
        const auto mode = static_cast<LedMode>(self->led_mode_.load(std::memory_order_relaxed));

        if (mode == LedMode::Manual) {
            // App drives GPIO_NUM_3 directly; the task must not touch it.
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        if (mode == LedMode::Blink || (self->led_override_enabled_.load(std::memory_order_relaxed) &&
                                       self->led_override_blink_.load(std::memory_order_relaxed))) {
            const bool phase = !self->led_override_phase_.load(std::memory_order_relaxed);
            self->led_override_phase_.store(phase, std::memory_order_relaxed);
            gpio_hold_dis((gpio_num_t)GPIO_NUM_3);
            gpio_set_level(GPIO_NUM_3, phase ? 0 : 1);
            gpio_hold_en((gpio_num_t)GPIO_NUM_3);
            const uint32_t period = phase
                                        ? self->led_on_ms_.load(std::memory_order_relaxed)
                                        : self->led_off_ms_.load(std::memory_order_relaxed);
            vTaskDelay(pdMS_TO_TICKS(period > 0 ? period : 500));
            continue;
        }

        if (mode == LedMode::HoldOff || (self->led_override_enabled_.load(std::memory_order_relaxed) &&
                                         !self->led_override_blink_.load(std::memory_order_relaxed))) {
            gpio_hold_dis((gpio_num_t)GPIO_NUM_3);
            gpio_set_level(GPIO_NUM_3, 1);
            gpio_hold_en((gpio_num_t)GPIO_NUM_3);
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        ChargeStatus::Snapshot snap{};
        const bool has_status = self && self->charge_status_;
        if (has_status) {
            self->charge_status_->Tick(esp_timer_get_time() / 1000);
            snap = self->charge_status_->Get();
        }
        gpio_hold_dis((gpio_num_t)GPIO_NUM_3);
        if ((!has_status || (!snap.charging && !snap.full)) &&
            self->led_activity_pulses_.load(std::memory_order_relaxed) > 0) {
            self->led_activity_pulses_.fetch_sub(1, std::memory_order_relaxed);
            gpio_set_level(GPIO_NUM_3, 0);
            vTaskDelay(pdMS_TO_TICKS(120));
            gpio_set_level(GPIO_NUM_3, 1);
            gpio_hold_en((gpio_num_t)GPIO_NUM_3);
            vTaskDelay(pdMS_TO_TICKS(180));
        } else if (has_status && snap.full) {
            gpio_set_level(GPIO_NUM_3, 0);
            gpio_hold_en((gpio_num_t)GPIO_NUM_3);
            vTaskDelay(pdMS_TO_TICKS(500));
        } else if (has_status && snap.charging) {
            // 股票终端：充电时 LED 保持熄灭（不闪烁；仅告警时由 AlertManager 接管闪烁）
            gpio_hold_dis((gpio_num_t)GPIO_NUM_3);
            gpio_set_level(GPIO_NUM_3, 1);
            gpio_hold_en((gpio_num_t)GPIO_NUM_3);
            vTaskDelay(pdMS_TO_TICKS(500));
        } else {
            gpio_set_level(GPIO_NUM_3, 1);
            gpio_hold_en((gpio_num_t)GPIO_NUM_3);
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
}

BoardPowerBsp::BoardPowerBsp(int epdPowerPin, int audioPowerPin, int audioAmpPin, int vbatPowerPin,
                             ChargeStatus* charge_status)
    : epdPowerPin_(epdPowerPin),
      audioPowerPin_(audioPowerPin),
      audioAmpPin_(audioAmpPin),
      vbatPowerPin_(vbatPowerPin),
      charge_status_(charge_status) {
    gpio_config_t gpio_conf = {};
    gpio_conf.intr_type     = GPIO_INTR_DISABLE;
    gpio_conf.mode          = GPIO_MODE_OUTPUT;
    gpio_conf.pin_bit_mask  = (0x1ULL << epdPowerPin_) | (0x1ULL << audioPowerPin_) | (0x1ULL << audioAmpPin_) | (0x1ULL << vbatPowerPin_);
    gpio_conf.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    gpio_conf.pull_up_en    = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));
    xTaskCreatePinnedToCore(PowerLedTask, "PowerLedTask", 3 * 1024, this, 2, NULL, 0);
}

BoardPowerBsp::~BoardPowerBsp() {
}

void BoardPowerBsp::PowerEpdOn() {
    gpio_hold_dis((gpio_num_t) epdPowerPin_);
    gpio_set_level((gpio_num_t) epdPowerPin_, 1);
    gpio_hold_en((gpio_num_t)epdPowerPin_);
}

void BoardPowerBsp::PowerEpdOff() {
    gpio_hold_dis((gpio_num_t) epdPowerPin_);
    gpio_set_level((gpio_num_t) epdPowerPin_, 0);
    gpio_hold_en((gpio_num_t)epdPowerPin_);
}

void BoardPowerBsp::PowerAmpOn() {
    gpio_hold_dis((gpio_num_t)audioAmpPin_);
    gpio_set_level((gpio_num_t) audioAmpPin_, 1);
    gpio_hold_en((gpio_num_t)audioAmpPin_);
}

void BoardPowerBsp::PowerAmpOff() {
    gpio_hold_dis((gpio_num_t)audioAmpPin_);
    gpio_set_level((gpio_num_t) audioAmpPin_, 0);
    gpio_hold_en((gpio_num_t)audioAmpPin_);
}

void BoardPowerBsp::PowerAudioOn() {
    gpio_hold_dis((gpio_num_t)audioPowerPin_);
    gpio_set_level((gpio_num_t) audioPowerPin_, 1);
    gpio_hold_en((gpio_num_t)audioPowerPin_);
}

void BoardPowerBsp::PowerAudioOff() {
    gpio_hold_dis((gpio_num_t)audioPowerPin_);
    gpio_set_level((gpio_num_t) audioPowerPin_, 0);
    gpio_hold_en((gpio_num_t)audioPowerPin_);
}

void BoardPowerBsp::VbatPowerOn() {
    gpio_hold_dis((gpio_num_t)vbatPowerPin_);
    gpio_set_level((gpio_num_t) vbatPowerPin_, 1);
    gpio_hold_en((gpio_num_t)vbatPowerPin_);
}

void BoardPowerBsp::VbatPowerOff() {
    gpio_hold_dis((gpio_num_t)vbatPowerPin_);
    gpio_set_level((gpio_num_t) vbatPowerPin_, 0);
    gpio_hold_en((gpio_num_t)vbatPowerPin_);
}

void BoardPowerBsp::SetFactoryLedOverride(bool enabled, bool blink) {
    led_override_enabled_.store(enabled, std::memory_order_relaxed);
    led_override_blink_.store(blink, std::memory_order_relaxed);
    led_override_phase_.store(false, std::memory_order_relaxed);
    if (enabled) {
        led_mode_.store(blink ? static_cast<int>(LedMode::Blink)
                              : static_cast<int>(LedMode::HoldOff),
                        std::memory_order_relaxed);
    } else {
        led_mode_.store(static_cast<int>(LedMode::Auto), std::memory_order_relaxed);
    }
}

void BoardPowerBsp::SetLedMode(LedMode mode) {
    led_mode_.store(static_cast<int>(mode), std::memory_order_relaxed);
    led_override_phase_.store(false, std::memory_order_relaxed);
}

void BoardPowerBsp::SetLedBlinkPeriod(uint32_t on_ms, uint32_t off_ms) {
    led_on_ms_.store(on_ms > 0 ? on_ms : 500, std::memory_order_relaxed);
    led_off_ms_.store(off_ms > 0 ? off_ms : 500, std::memory_order_relaxed);
}

void BoardPowerBsp::FlashActivityLed() {
    led_activity_pulses_.store(1, std::memory_order_relaxed);
}
