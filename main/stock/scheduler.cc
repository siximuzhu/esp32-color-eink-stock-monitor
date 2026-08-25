#include "scheduler.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstring>

#include "config.h"
#include "rtc_pcf8563.h"

namespace stock {

static const char* kTag = "StockScheduler";

namespace {
// 交易时段（比实际开市各延长 15 分钟，使 11:30 / 15:00 闭市补刷落在交易时段内）
constexpr int kMorningStart = 9 * 60 + 30;   // 9:30
constexpr int kMorningEnd = 11 * 60 + 45;    // 11:45
constexpr int kAfternoonStart = 13 * 60;     // 13:00
constexpr int kAfternoonEnd = 15 * 60 + 15;  // 15:15

// 交易日判断：周一~周五
bool IsWeekday(int wday) {
    return wday >= 1 && wday <= 5;  // tm_wday: 0=周日
}

void AdvanceToNextDay(struct tm& t) {
    t.tm_mday += 1;
    t.tm_hour = 0;
    t.tm_min = 0;
    t.tm_sec = 0;
    mktime(&t);
}
}  // namespace

void Scheduler::ConfigureButtonGpio() {
    // GPIO0 按键复用配置：正常运行作为"配置/清告警"按键（输入上拉，低电平按下）。
    // 仅进入深睡前由 EnterDeepSleep() 通过 EXT0 将该引脚重新配置为唤醒源，
    // 唤醒后系统重启并再次执行，自动恢复为按键模式。
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << BOOT_BUTTON_GPIO;
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&cfg);
}

void Scheduler::Init(RtcPcf8563* rtc) {
    rtc_ = rtc;
    ConfigureButtonGpio();
}

TimeInfo Scheduler::GetTime() {
    TimeInfo ti;
    if (!rtc_) return ti;
    struct tm t = {};
    if (!rtc_->GetTime(t)) {
        return ti;
    }
    ti.valid = true;
    ti.year = t.tm_year + 1900;
    ti.month = t.tm_mon + 1;
    ti.mday = t.tm_mday;
    ti.wday = t.tm_wday;
    ti.hour = t.tm_hour;
    ti.minute = t.tm_min;
    ti.second = t.tm_sec;
    return ti;
}

bool Scheduler::IsTradingDay(const TimeInfo& t) const {
    return IsWeekday(t.wday);
}

bool Scheduler::InMorningSession(const TimeInfo& t) const {
    const int m = t.MinutesOfDay();
    return m >= kMorningStart && m < kMorningEnd;
}

bool Scheduler::InAfternoonSession(const TimeInfo& t) const {
    const int m = t.MinutesOfDay();
    return m >= kAfternoonStart && m < kAfternoonEnd;
}

bool Scheduler::IsTradingTime(const TimeInfo& t) const {
    return IsTradingDay(t) && (InMorningSession(t) || InAfternoonSession(t));
}

bool Scheduler::IsStockTick(const TimeInfo& t) const {
    return (t.minute % 3) == 0;
}

bool Scheduler::IsBatteryTick(const TimeInfo& t) const {
    return (t.minute % 20) == 0;
}

bool Scheduler::ComputeNextWake(const TimeInfo& now, struct tm& next) const {
    if (!now.valid) {
        return false;
    }

    // 构建当前时间
    struct tm cur = {};
    cur.tm_year = now.year - 1900;
    cur.tm_mon = now.month - 1;
    cur.tm_mday = now.mday;
    cur.tm_hour = now.hour;
    cur.tm_min = now.minute;
    cur.tm_sec = now.second;
    mktime(&cur);

    const int cur_min = now.MinutesOfDay();

    // 下一次 20 分钟电池唤醒（用分钟数计算，避免跨小时边界错误）
    struct tm batt_next = cur;
    int next_batt_mod = ((cur_min / 20) + 1) * 20;
    if (next_batt_mod >= 24 * 60) {
        next_batt_mod -= 24 * 60;
    }
    batt_next.tm_hour = next_batt_mod / 60;
    batt_next.tm_min = next_batt_mod % 60;
    batt_next.tm_sec = 0;
    if (batt_next.tm_hour == 0 && batt_next.tm_min == 0 && cur_min >= 23 * 60 + 40) {
        AdvanceToNextDay(batt_next);
    }
    mktime(&batt_next);

    // 下一次行情唤醒（仅交易日）
    struct tm stock_next = cur;
    stock_next.tm_sec = 0;
    bool stock_found = false;

    if (IsTradingDay(now)) {
        int next_tick = 0;
        if (cur_min < kMorningStart) {
            // 开盘前 → 9:30
            stock_next.tm_hour = 9;
            stock_next.tm_min = 30;
            stock_found = true;
        } else if (InMorningSession(now)) {
            // 上午盘中 → 下一 3 分钟点（分钟数滚动计算）
            next_tick = ((cur_min / 3) + 1) * 3;
            if (next_tick < kMorningEnd) {
                stock_next.tm_hour = next_tick / 60;
                stock_next.tm_min = next_tick % 60;
                stock_found = true;
            } else {
                // 已过 11:45 → 13:00
                stock_next.tm_hour = 13;
                stock_next.tm_min = 0;
                stock_found = true;
            }
        } else if (cur_min >= kMorningEnd && cur_min < kAfternoonStart) {
            // 午休 → 13:00
            stock_next.tm_hour = 13;
            stock_next.tm_min = 0;
            stock_found = true;
        } else if (InAfternoonSession(now)) {
            // 下午盘中 → 下一 3 分钟点
            next_tick = ((cur_min / 3) + 1) * 3;
            if (next_tick < kAfternoonEnd) {
                stock_next.tm_hour = next_tick / 60;
                stock_next.tm_min = next_tick % 60;
                stock_found = true;
            } else {
                // 已过 15:15 → 下一交易日 9:30
                stock_found = false;
            }
        } else {
            // 收盘后 → 下一交易日 9:30
            stock_found = false;
        }
    }

    if (!stock_found) {
        // 下一交易日 9:30
        struct tm d = cur;
        d.tm_sec = 0;
        for (int i = 0; i < 8; ++i) {
            AdvanceToNextDay(d);
            if (IsWeekday(d.tm_wday)) {
                stock_next = d;
                stock_next.tm_hour = 9;
                stock_next.tm_min = 30;
                stock_next.tm_sec = 0;
                mktime(&stock_next);
                stock_found = true;
                break;
            }
        }
    }

    // 取两者较早者
    if (stock_found) {
        const time_t t_batt = mktime(&batt_next);
        const time_t t_stock = mktime(&stock_next);
        if (t_stock < t_batt) {
            next = stock_next;
        } else {
            next = batt_next;
        }
    } else {
        next = batt_next;
    }

    char buf[32];
    strftime(buf, sizeof(buf), "%m-%d %H:%M", &next);
    ESP_LOGI(kTag, "Next wake: %s", buf);
    return true;
}

bool Scheduler::ComputeNextWakeTest(const TimeInfo& now, struct tm& next) const {
    if (!now.valid) {
        return false;
    }
    struct tm cur = {};
    cur.tm_year = now.year - 1900;
    cur.tm_mon = now.month - 1;
    cur.tm_mday = now.mday;
    cur.tm_hour = now.hour;
    cur.tm_min = now.minute;
    cur.tm_sec = now.second;
    mktime(&cur);

    // 测试模式：固定 1 分钟唤醒间隔（临时验证 RTC 闹钟唤醒），验证后改回 3 分钟
    time_t target = mktime(&cur) + 1 * 60;
    localtime_r(&target, &cur);
    cur.tm_sec = 0;  // PCF8563 闹钟为分钟级（无秒）
    mktime(&cur);
    next = cur;
    char buf[32];
    strftime(buf, sizeof(buf), "%m-%d %H:%M:%S", &next);
    ESP_LOGI(kTag, "Next wake(test): %s", buf);
    return true;
}

void Scheduler::ArmAlarm(const struct tm& next) {
    if (!rtc_) return;
    // 确保目标时间严格在未来，避免闹钟立即触发造成反复唤醒/刷新
    struct tm target = next;
    struct tm cur = {};
    if (rtc_->GetTime(cur)) {
        time_t cur_t = mktime(&cur);
        time_t tgt_t = mktime(&target);
        if (tgt_t <= cur_t) {
            tgt_t = cur_t + 60;
            localtime_r(&tgt_t, &target);
            char buf[32];
            strftime(buf, sizeof(buf), "%m-%d %H:%M", &target);
            ESP_LOGW(kTag, "Alarm target in past, bumped to %s", buf);
        }
    }
    rtc_->DisableAlarm();
    rtc_->ClearAlarmFlag();
    rtc_->SetAlarm(target);
}

void Scheduler::DisarmAlarm() {
    if (!rtc_) return;
    rtc_->DisableAlarm();
    rtc_->ClearAlarmFlag();
    rtc_->StopCountdownTimer();
    rtc_->ClearTimerFlag();
}

void Scheduler::ClearRtcInterrupt() {
    if (!rtc_) return;
    rtc_->ClearTimerFlag();
    rtc_->ClearAlarmFlag();
}

void Scheduler::EnterDeepSleep(int64_t wake_us) {
    // 外部唤醒：GPIO0 复用为深睡唤醒引脚（RTC-GPIO EXT0，低电平唤醒）。
    // 该引脚正常运行是"配置/清告警"按键（Init 已配置为输入上拉），
    // 仅在进入深睡前通过本函数配置为 EXT0 唤醒源；唤醒后系统重启，
    // Init 再次执行，GPIO0 自动恢复为按键模式——实现引脚复用。
    // 保持 RTC 外设域上电：EXT0 唤醒仅在 RTC 外设开启期间有效，
    // 同时保证 GPIO0 的上拉（Init 中 gpio_config 已配置）在深睡时保持，
    // 即 GPIO0 悬空为高、按下拉低触发唤醒。
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_err_t err = esp_sleep_enable_ext0_wakeup(BOOT_BUTTON_GPIO, 0 /* 低电平唤醒 */);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "deep sleep ext0 wakeup config failed: %s", esp_err_to_name(err));
    }
    if (wake_us > 0) {
        esp_sleep_enable_timer_wakeup(wake_us);
    }
    ESP_LOGI(kTag, "Entering deep sleep (wake in %lld ms)...",
             static_cast<long long>(wake_us / 1000));
    esp_deep_sleep_start();
    // 不会返回
}

void Scheduler::EnterLowBatterySleep() {
    // 低电量保护深睡：所有功能失效（无定时唤醒、无按键 EXT0 唤醒），
    // 仅充电检测引脚（CHARGE_DETECT_GPIO）电平变化可唤醒——只有插上充电器才恢复。
    // 充电检测由外部电路驱动，充电时拉低（CHARGE_DETECT_CHARGING_LEVEL=0）。
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    const uint64_t mask = (1ULL << CHARGE_DETECT_GPIO);
    esp_err_t err = esp_sleep_enable_ext1_wakeup(mask, ESP_EXT1_WAKEUP_ANY_LOW);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "low-battery ext1 wakeup config failed: %s", esp_err_to_name(err));
    }
    ESP_LOGI(kTag, "Entering low-battery deep sleep (charge to wake)");
    esp_deep_sleep_start();
    // 不会返回
}

void Scheduler::EnterLightSleepForAlert() {
    // 告警闪烁循环：使用 RTC 倒计时定时器(3s) + 按键 GPIO 唤醒
    if (rtc_) {
        rtc_->StopCountdownTimer();
        rtc_->ClearTimerFlag();
        rtc_->StartCountdownTimer(3);
    }

    // 按键 GPIO 唤醒（轻睡眠）
    gpio_wakeup_enable(BOOT_BUTTON_GPIO, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(RTC_INT_GPIO, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();

    esp_light_sleep_start();

    // 唤醒后清除标志
    if (rtc_) {
        rtc_->ClearTimerFlag();
        rtc_->ClearAlarmFlag();
    }
}

WakeReason Scheduler::DetectWakeReason() const {
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    ESP_LOGI(kTag, "Wake cause=%d gpio0=%d gpio5=%d", static_cast<int>(cause),
             gpio_get_level(BOOT_BUTTON_GPIO), gpio_get_level(RTC_INT_GPIO));
    // 深睡 EXT0 = GPIO0 按键唤醒：明确是按键，不依赖当前是否仍按住。
    // 注意：Init() 硬件初始化（含 EPD busy 等待）可能耗时 ~20s，按键早已松开，
    // 若用 IsButtonPressed() 判断会被误判为定时唤醒，导致丢失按键后的 90s 待机窗口。
    if (cause == ESP_SLEEP_WAKEUP_EXT0) {
        return WakeReason::Button;
    }
    // 定时唤醒：若按键恰好被按住则视为按键，否则定时
    if (cause == ESP_SLEEP_WAKEUP_TIMER) {
        return IsButtonPressed() ? WakeReason::Button : WakeReason::Scheduled;
    }
    // 冷启动（UNDEFINED）/其他（EXT1 充电唤醒等）：按键被按住视为按键唤醒
    return IsButtonPressed() ? WakeReason::Button : WakeReason::Scheduled;
}

bool Scheduler::IsButtonPressed() {
    return gpio_get_level(BOOT_BUTTON_GPIO) == 0;
}

int64_t Scheduler::MeasureButtonHoldMs() {
    if (!IsButtonPressed()) {
        return 0;
    }
    const int64_t start = esp_timer_get_time() / 1000;
    while (IsButtonPressed()) {
        if ((esp_timer_get_time() / 1000 - start) > 6000) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return (esp_timer_get_time() / 1000) - start;
}

}  // namespace stock
