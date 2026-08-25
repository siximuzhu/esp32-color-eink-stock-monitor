#include "battery.h"

#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "charge_status.h"

namespace stock {

static const char* kTag = "StockBattery";

void Battery::Init() {
    if (inited_) {
        return;
    }
    inited_ = true;
}

bool Battery::ReadVoltageOnce(uint16_t& mv) {
    static adc_oneshot_unit_handle_t adc_handle = nullptr;
    static adc_cali_handle_t cali_handle = nullptr;

    if (adc_handle == nullptr) {
        adc_oneshot_unit_init_cfg_t init_cfg = {
            .unit_id = ADC_UNIT_1,
            .ulp_mode = ADC_ULP_MODE_DISABLE,
        };
        if (adc_oneshot_new_unit(&init_cfg, &adc_handle) != ESP_OK) {
            adc_handle = nullptr;
            return false;
        }
        adc_oneshot_chan_cfg_t ch_cfg = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        if (adc_oneshot_config_channel(adc_handle, ADC_CHANNEL_3, &ch_cfg) != ESP_OK) {
            return false;
        }
        adc_cali_curve_fitting_config_t cali_cfg = {
            .unit_id = ADC_UNIT_1,
            .chan = ADC_CHANNEL_3,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali_handle);
    }

    if (cali_handle == nullptr) {
        return false;
    }

    int raw = 0, raw_mv = 0;
    if (adc_oneshot_read(adc_handle, ADC_CHANNEL_3, &raw) != ESP_OK) {
        return false;
    }
    if (adc_cali_raw_to_voltage(cali_handle, raw, &raw_mv) != ESP_OK) {
        return false;
    }
    // 原板级实现：分压后电压 * 2 得到电池电压
    mv = static_cast<uint16_t>(raw_mv * 2);
    return true;
}

BatterySnapshot Battery::Sample(ChargeStatus* charge_status) {
    BatterySnapshot snap;
    Init();

    constexpr int kSampleCount = 10;
    int sum = 0, valid = 0;
    for (int i = 0; i < kSampleCount; ++i) {
        uint16_t mv = 0;
        if (ReadVoltageOnce(mv)) {
            sum += mv;
            ++valid;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }

    if (valid == 0) {
        snap.valid = false;
        return snap;
    }

    const int avg = sum / valid;
    int percent = (-1 * avg * avg + 9016 * avg - 19189000) / 10000;
    percent = percent > 100 ? 100 : (percent < 0 ? 0 : percent);

    snap.voltage_mv = static_cast<uint16_t>(avg);
    snap.percent = static_cast<uint8_t>(percent);
    snap.valid = true;
    snap.low_protect = avg < kLowVoltageProtectMv;
    snap.low_warn = avg < kLowVoltageWarnMv;
    snap.charging = charge_status ? charge_status->Get().charging : false;
    snap.full = charge_status ? charge_status->Get().full : false;

    // 低电压保护锁定（低于阈值后停止屏幕刷新与蜂鸣器）
    if (snap.low_protect) {
        protect_active_ = true;
    } else if (snap.voltage_mv >= kLowVoltageProtectMv + 100) {
        // 回升 100mV 才解除保护，防止抖动
        protect_active_ = false;
    }
    snap.low_protect = protect_active_;

    ESP_LOGI(kTag, "Battery: %umV %u%% charging=%d protect=%d",
             avg, percent, snap.charging ? 1 : 0, protect_active_ ? 1 : 0);
    return snap;
}

}  // namespace stock
