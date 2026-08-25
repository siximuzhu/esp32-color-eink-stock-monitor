/**
 * @file battery.h
 * @brief 电池电压/电量采集（多次采样均值滤波）+ 低电压保护
 */
#ifndef STOCK_BATTERY_H
#define STOCK_BATTERY_H

#include <cstdint>

class ChargeStatus;

namespace stock {

// 低电压保护阈值（mV）：低于此值停止屏幕刷新与蜂鸣器输出，防止锂电池过放
constexpr int kLowVoltageProtectMv = 3000;
// 临界警告阈值（mV）
constexpr int kLowVoltageWarnMv = 3300;
// 低电量保护阈值（电量百分比）：低于此值且未充电 → 深睡只等充电唤醒
constexpr uint8_t kLowBatteryPercent = 3;

struct BatterySnapshot {
    uint16_t voltage_mv = 0;  // 平均电压
    uint8_t percent = 0;      // 电量百分比 0-100
    bool valid = false;       // 采样是否有效
    bool low_protect = false; // 是否触发低电压保护（< 3.0V）
    bool low_warn = false;    // 是否进入低电量警告（< 3.3V）
    bool charging = false;    // 是否充电中
    bool full = false;        // 是否充满
};

class Battery {
public:
    Battery() = default;

    // 初始化 ADC（首次调用时）
    void Init();

    // 多次采样取平均，返回快照
    BatterySnapshot Sample(ChargeStatus* charge_status);

    // 低电压保护是否生效
    bool IsProtectActive() const { return protect_active_; }

private:
    bool ReadVoltageOnce(uint16_t& mv);
    bool inited_ = false;
    bool protect_active_ = false;
};

}  // namespace stock

#endif  // STOCK_BATTERY_H
