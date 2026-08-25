/**
 * @file alert_manager.h
 * @brief 价格告警完整逻辑
 *
 * - 上涨 ≥ 上涨预警价 或 下跌 ≤ 下跌预警价 → 触发告警
 * - 首次触发：蜂鸣器"滴滴"两声、LED 每 3 秒周期性闪烁
 * - 防重复抖动：价格脱离阈值区间后再次触碰才可再次触发
 * - 告警状态最长 10 分钟，超时自动停止 LED 闪烁并退出告警
 * - 短按按键清除告警
 */
#ifndef STOCK_ALERT_MANAGER_H
#define STOCK_ALERT_MANAGER_H

#include <cstdint>

#include "stock_config.h"

class BoardPowerBsp;

namespace stock {

class Beeper;

// 告警 LED 闪烁时长上限（10 分钟）
constexpr int64_t kAlertTimeoutUs = 10LL * 60 * 1000 * 1000;

class AlertManager {
public:
    AlertManager() = default;

    void Init(BoardPowerBsp* power, Beeper* beeper);

    // 行情更新时检查该股票是否进入/离开告警区间
    void UpdatePrice(int index, const StockConfig& cfg, float price);

    // 全局告警是否激活（LED 闪烁 + 轻睡眠模式）
    bool IsAlertActive() const { return alert_active_; }

    // 该股票当前是否处于告警（界面标红）
    bool IsStockAlerting(int index) const;

    // 清除告警（短按按键 / 10 分钟超时）
    void ClearAlert();

    // 是否已到 10 分钟超时
    bool IsTimeout() const;

    // LED 闪烁一拍（供告警轻睡眠循环调用）：亮约 300ms 后灭
    void BlinkLedTick();

    // 直接控制 LED 电平（手动模式）：on=true 点亮
    void SetLedOn(bool on);

private:
    void StartAlert();
    void ConfigureLedGpio();

    struct StockAlertState {
        bool in_zone = false;  // 当前价格是否处于告警区间（防抖）
        bool alerted = false;  // 该股票是否告警（界面标红）
    };

    StockAlertState states_[kMaxStocks];
    bool alert_active_ = false;
    int64_t alert_start_us_ = 0;

    BoardPowerBsp* power_ = nullptr;
    Beeper* beeper_ = nullptr;
    bool led_gpio_ready_ = false;
};

}  // namespace stock

#endif  // STOCK_ALERT_MANAGER_H
