/**
 * @file scheduler.h
 * @brief RTC 硬件唤醒调度 + 低功耗策略
 *
 * - 仅交易日 9:30–11:45、13:00–15:15 拉取行情；其余时段深度睡眠省电
 * - 交易时段每 3 分钟唤醒一次；每 20 分钟唤醒采集电池
 * - 所有定时唤醒统一依靠外部 RTC(PCF8563) 硬件唤醒源，不依赖 FreeRTOS 软件定时器
 * - 按键 GPIO_NUM_0 支持唤醒（长按进配置模式 / 短按清告警）
 */
#ifndef STOCK_SCHEDULER_H
#define STOCK_SCHEDULER_H

#include <cstdint>
#include <ctime>

class RtcPcf8563;

namespace stock {

// 从 RTC 读取到的时间信息（北京时间）
struct TimeInfo {
    bool valid = false;
    int year = 0;
    int month = 0;   // 1-12
    int mday = 0;    // 1-31
    int wday = 0;    // 0=周日
    int hour = 0;
    int minute = 0;
    int second = 0;

    int MinutesOfDay() const { return hour * 60 + minute; }
};

// 唤醒原因
enum class WakeReason {
    Scheduled,  // RTC 定时唤醒（闹钟/倒计时）
    Button,     // 按键唤醒
    Unknown,
};

class Scheduler {
public:
    // 配置 GPIO0 为输入上拉（按键复用：正常作为配置/清告警按键）。
    // 需在硬件初始化之前调用，以便在唤醒早期判断唤醒原因（用户按键后尚未松开）
    static void ConfigureButtonGpio();

    void Init(RtcPcf8563* rtc);

    // 读取 RTC 时间
    TimeInfo GetTime();

    // 时间/交易日判断
    bool IsTradingDay(const TimeInfo& t) const;   // 周一~周五
    bool IsTradingTime(const TimeInfo& t) const;  // 9:30-11:45 / 13:00-15:15
    bool InMorningSession(const TimeInfo& t) const;
    bool InAfternoonSession(const TimeInfo& t) const;
    bool IsStockTick(const TimeInfo& t) const;    // 分钟能被 3 整除（3 分钟唤醒点）
    bool IsBatteryTick(const TimeInfo& t) const;  // 分钟能被 20 整除

    // 计算下次唤醒时间（考虑交易时段 3 分钟 / 20 分钟电池 / 下个交易日 9:30）
    bool ComputeNextWake(const TimeInfo& now, struct tm& next) const;

    // 测试模式：总是取下一个 3 分钟唤醒点（忽略交易日/交易时段）
    bool ComputeNextWakeTest(const TimeInfo& now, struct tm& next) const;

    // 设置外部 RTC 闹钟到 next 时刻（重新武装）
    void ArmAlarm(const struct tm& next);
    void DisarmAlarm();

    // 深度睡眠（内部 RTC 定时器定时唤醒 + GPIO0 按键 / RTC INT GPIO5 唤醒）
    void EnterDeepSleep(int64_t wake_us);

    // 低电量保护深睡：关闭定时/按键唤醒，仅充电检测引脚可唤醒（插电才恢复）
    void EnterLowBatterySleep();

    // 轻睡眠（告警闪烁循环用，定时由 RTC 倒计时 + 按键 GPIO 唤醒）
    void EnterLightSleepForAlert();

    // 唤醒原因判断（需在启动早期调用）
    WakeReason DetectWakeReason() const;

    // 是否按下了按键（GPIO0 低电平）
    static bool IsButtonPressed();

    // 测量按键按住时长（毫秒），等待松开
    static int64_t MeasureButtonHoldMs();

    // 清除 RTC 中断标志（唤醒后调用）
    void ClearRtcInterrupt();

private:
    RtcPcf8563* rtc_ = nullptr;
};

}  // namespace stock

#endif  // STOCK_SCHEDULER_H
