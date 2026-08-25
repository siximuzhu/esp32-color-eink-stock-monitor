#include "stock_app.h"

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <algorithm>
#include <cstdlib>
#include <ctime>

#include "esp_rtc_time.h"

#include "board_power_bsp.h"
#include "charge_status.h"
#include "config_server.h"
#include "config.h"
#include "rtc_pcf8563.h"
#include "stock_data.h"

namespace stock {

static const char* kTag = "StockApp";

// 深睡后仍保留的运行时状态（RTC 慢速内存，不随深睡丢失）
namespace {
RTC_DATA_ATTR int32_t g_daily_full_day = 0;   // 最近一次全刷的日期 yyyymmdd
RTC_DATA_ATTR int32_t g_last_batt_percent = -1;  // 最近展示的电量
RTC_DATA_ATTR int32_t g_last_sync_day = 0;    // 最近一次 NTP 同步日期 yyyymmdd
RTC_DATA_ATTR int32_t g_net_error_shown = 0;  // 断网提示是否已展示（0/1，单次断网只展示一次）
RTC_DATA_ATTR int32_t g_waiting_shown = 0;    // 等待时间同步页是否已展示（0/1）
RTC_DATA_ATTR int32_t g_last_batt_draw_mod = -1;  // 上次电池页绘制的分钟(当日 minutes-of-day)
RTC_DATA_ATTR bool g_pending_force_refresh = false;  // 配置保存后待强制刷新（直到成功重绘才清除）
RTC_DATA_ATTR int32_t g_sleep_start_s = 0;  // 上次进入深睡的 esp_timer 秒（int32，深睡保留可靠；int64 在深睡唤醒后会被清零）
}  // namespace

StockApp& StockApp::Instance() {
    static StockApp app;
    return app;
}

StockApp::~StockApp() = default;

void StockApp::Init() {
    if (inited_) return;

    StockConfigStore::Instance().Init();
    cfg_ = StockConfigStore::Instance().Get();

    hw_.Init();
    epd_.Init(hw_.Display());
    ui_.Init(&epd_);
    battery_.Init();
    beeper_.Init(&hw_);
    scheduler_.Init(hw_.Rtc());
    alerts_.Init(hw_.Power(), &beeper_);
    network_.Init();

    // 配置保存回调（HTTP 服务线程中触发）
    ConfigServer::Instance().OnConfigSaved([this]() { config_saved_.store(true); });

    // 冷启动时清理旧闹钟
    scheduler_.DisarmAlarm();

    inited_ = true;
    ESP_LOGI(kTag, "StockApp initialized");
}

void StockApp::Run() {
    // 开机早期读取 GPIO0（Init 之前）：真正的按键唤醒时用户手指仍在按键上
    // （EXT0 刚触发，低电平）；定时/其他提前唤醒时按键未被按下（上拉为高）。
    // 用于判断是否进入 90s 待机窗口（仅按键唤醒才保持 90s）。
    const bool btn_pressed_early = (gpio_get_level(BOOT_BUTTON_GPIO) == 0);
    Init();
    ESP_LOGI(kTag, "Boot, wake reason handling");

    // 区分按键/定时唤醒（在 Init 之后执行：此时 cfg_ 已从 NVS 加载，
    // 用"实际配置的刷新间隔"计算阈值，避免定时唤醒被误判为按键唤醒导致 90s 待机）：
    //  - esp_sleep_get_wakeup_cause() 在此板深睡唤醒后始终返回 0，不可用于区分；
    //  - 改用 esp_timer 时间差（跨深睡连续，ESP-IDF 自动基于 RTC 校准），
    //    用 int32 秒存储深睡开始时间，避免 int64 RTC_DATA_ATTR 深睡唤醒后被清零；
    //  - 距上次深睡不足"一个刷新周期 - 10s"即用户提前按键唤醒（进入按键后的 90s 待机窗口）；
    //  - 只有按键唤醒才 WaitForPotentialConfig(90s)，定时唤醒刷屏后立即深睡。
    int32_t now_s = 0;
    int32_t elapsed_s = 0;
    if (g_sleep_start_s > 0) {
        now_s = static_cast<int32_t>(esp_timer_get_time() / 1000000);
        elapsed_s = now_s - g_sleep_start_s;
    }

    // 低电量保护：电量 <3% 且未充电 → 绘制低电量页并进入"仅充电可唤醒"深睡。
    // 此检查在所有功能（行情/告警/按键）之前，低电量期间一切功能失效。
    BatterySnapshot batt = battery_.Sample(hw_.Charge());
    if (batt.valid && batt.percent < kLowBatteryPercent && !batt.charging) {
        EnterLowBatteryProtection(batt);
        return;  // 进入深睡，不返回
    }

    // 用户需求：
    //  - 定时唤醒：仅交易时段（周一~周五 9:30-11:45/13:00-15:15）刷新；非交易时段不刷新；
    //  - 按键唤醒：任何时间都刷新 + 保持 90s 待机（长按进配置/短按清告警）。
    // 该板 esp_sleep_get_wakeup_cause() 深睡后恒 0，无法直接区分定时/按键唤醒，
    // 因此以"按键是否被实际按下"作为按键唤醒的判定依据：
    //  ① 开机早期 EXT0 刚触发时按键仍在按下（btn_pressed_early）；
    //  ② 或唤醒早期 1.5s 内检测到按下（捕捉快速点按/再次按下）。
    bool button_pressed = btn_pressed_early;
    const int64_t detect_start = esp_timer_get_time() / 1000;
    while (!button_pressed && (esp_timer_get_time() / 1000 - detect_start) < 1500) {
        if (Scheduler::IsButtonPressed()) {
            button_pressed = true;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    ESP_LOGW(kTag,
             "Wake classify: sleep_start=%d now=%d elapsed=%d thresh=%d button=%d",
             g_sleep_start_s, now_s, elapsed_s, cfg_.refresh_interval_min * 60 - 10,
             button_pressed ? 1 : 0);

    if (button_pressed) {
        // 真正的按键唤醒：总是刷新 + 90s 待机
        HandleButtonWake();
        ESP_LOGI(kTag, "Button wake: refresh + stay-awake 90s for config");
        WaitForPotentialConfig(90000);
    } else {
        // 定时唤醒：交易时段刷新，非交易时段不刷新（仅每 20 分钟电池采样）
        HandleScheduledWake();
    }

    // 若告警仍激活则进入告警轻睡眠循环
    if (alerts_.IsAlertActive()) {
        RunAlertLoop();
    }

    // 安排下次唤醒并进入深睡
    ESP_LOGW(kTag, "Wake handling done, preparing deep sleep");
    SleepToNextWake();
}

// 尝试联网并同步时间；成功返回 true
static bool TryNetworkSync(TerminalConfig& cfg, NetworkService& net, RtcPcf8563* rtc,
                           bool& synced, int32_t& last_sync_day) {
    if (!net.ConnectStation(cfg.wifi_ssid, cfg.wifi_pass, 20000)) {
        return false;
    }
    // NTP 有 1~5s 启动延迟，等待 20s 确保首次同步完成
    if (!net.SyncTime(rtc, 20)) {
        return false;
    }
    synced = true;
    StockConfigStore::Instance().MarkTimeSynced(true);
    cfg.time_synced = true;

    // 记录同步日期（读取 RTC 当前时间）
    struct tm t = {};
    if (rtc && rtc->GetTime(t)) {
        last_sync_day = (t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday;
    }
    return true;
}

void StockApp::HandleButtonWake() {
    ESP_LOGI(kTag, "Button wake");
    scheduler_.ClearRtcInterrupt();
    // 按键唤醒：立即清除告警并拉取最新行情刷新屏幕。
    // 注意：不再在此阻塞等待按键松开/判断长按（MeasureButtonHoldMs 最长等待 6s），
    // 否则用户按键唤醒后继续按住等待屏幕响应时，会被误判为"长按 ≥3s"而进入
    // 配置模式，导致屏幕停留在配置页/全白。长按进配置的判断统一放在 Run() 的
    // 90s 待机窗口 WaitForPotentialConfig() 中。
    if (alerts_.IsAlertActive()) {
        alerts_.ClearAlert();
        ESP_LOGI(kTag, "Short press: alert cleared");
    }
    // 冲突说明：此处拉行情 + 全刷（约 15~20s）是同步执行的，期间系统尚未进入深睡、
    // 也尚未配置 5 分钟 RTC 定时器（定时唤醒仅在 SleepToNextWake 进入深睡时配置，
    // 配置后立即深睡才开始计时）。因此"恰好 5 分钟到点"不会打断本次刷新，
    // 与定时唤醒流程不存在冲突。深睡期间 EXT0 按键与 5 分钟定时是两个独立唤醒源，
    // 谁先触发谁唤醒，唤醒后统一走本流程并重新武装定时器。
    // force=true：按键唤醒是用户主动操作，即使行情价格无变化也强制刷新屏幕
    // （更新时间显示、确认设备响应；绕过"内容无变化跳过刷新"的省屏逻辑）。
    DoStockUpdate(scheduler_.GetTime(), true /* force */);
}

void StockApp::HandleScheduledWake() {
    scheduler_.ClearRtcInterrupt();

    TimeInfo t = scheduler_.GetTime();
    if (!t.valid) {
        ESP_LOGW(kTag, "RTC time invalid, trying network sync");
        bool synced = false;
        TryNetworkSync(cfg_, network_, hw_.Rtc(), synced, g_last_sync_day);
        t = scheduler_.GetTime();
    }

    // 从未获取有效网络时间：先联网同步（同步成功后继续调度）
    if (!cfg_.time_synced) {
        bool synced = false;
        if (TryNetworkSync(cfg_, network_, hw_.Rtc(), synced, g_last_sync_day)) {
            t = scheduler_.GetTime();
            g_waiting_shown = 0;
            g_net_error_shown = 0;
        } else {
            // 无网络：不拉取行情，展示等待时间页（单次只展示一次，避免反复刷屏）
            if (g_waiting_shown == 0) {
                g_waiting_shown = 1;
                ui_.DrawWaitingTime();
            }
            return;
        }
    }

    if (!t.valid) {
        return;
    }

    // 冷启动或每日 9:30 重新同步一次时间（校正 RTC 漂移）
    const bool first_boot = (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_UNDEFINED);
    const int today = t.year * 10000 + t.month * 100 + t.mday;
    if ((first_boot || (t.hour == 9 && t.minute == 30)) && g_last_sync_day != today) {
        bool synced = false;
        TryNetworkSync(cfg_, network_, hw_.Rtc(), synced, g_last_sync_day);
        if (synced) {
            t = scheduler_.GetTime();
        }
    }

#ifdef STOCK_LOWPOWER_DEBUG
    // 【低功耗调试】屏蔽非交易日/非交易时段限制，每次 5 分钟唤醒都拉取行情刷新，
    // 便于通过屏幕观察深睡唤醒/定时唤醒是否正常（验证完成后删除本分支恢复正式调度）
    (void)first_boot;
    DoStockUpdate(t);
#else
    // 正式调度：交易时段（9:30-11:45 / 13:00-15:15）每次唤醒都拉取行情并刷新；
    // 非交易时段（9:30 前/11:45-13:00/15:15 后、周末）不刷新屏幕——
    // 用户需求：非交易时间段不定时唤醒刷新，只响应按键刷新唤醒。
    // 说明：交易时段已比实际开市（11:30 / 15:00 收盘）各延长 15 分钟，
    // 因此 11:30 / 15:00 闭市补刷自然落在交易时段内，作为普通盘中刷新完成，
    // 无需特殊处理，保证屏幕一定显示闭市最终数据。
    if (scheduler_.IsTradingTime(t)) {
        DoStockUpdate(t);
    }
#endif
}

void StockApp::DoStockUpdate(const TimeInfo& t, bool force) {
    // 配置保存后的待强制刷新：即使本次网络未就绪导致 early return，
    // 标志保持置位，后续每次唤醒都会继续强制重绘，直到成功恢复行情主界面
    const bool effective_force = force || g_pending_force_refresh;

    BatterySnapshot batt = battery_.Sample(hw_.Charge());
    // 低电压保护：停止屏幕刷新与蜂鸣器输出，防止锂电池过放
    beeper_.SetMute(batt.low_protect);
    if (batt.low_protect) {
        ESP_LOGW(kTag, "Low voltage protection active, skip screen refresh");
        return;
    }

    // 从未获取有效网络时间：不主动拉取行情（等待页通常已由调度流程绘制）
    if (!cfg_.time_synced) {
        if (g_waiting_shown == 0) {
            g_waiting_shown = 1;
            ui_.DrawWaitingTime();
        }
        return;
    }

    // 连接 WiFi（无网络禁止发起股票请求）
    if (!network_.IsConnected()) {
        if (!network_.ConnectStation(cfg_.wifi_ssid, cfg_.wifi_pass, 25000)) {
            // WiFi 断开状态：屏幕展示网络异常提示（单次断网只展示一次，保护屏幕寿命）
            ESP_LOGW(kTag, "WiFi connect failed, show network error");
            if (g_net_error_shown == 0) {
                g_net_error_shown = 1;
                ui_.DrawNetworkError(t.valid, t.hour, t.minute);
            }
            return;
        }
    }

    // 拉取行情
    StockDataFetcher fetcher;
    std::vector<StockQuote> quotes;
    if (!fetcher.Fetch(cfg_, quotes)) {
        // 请求超时 / 解析失败：保留原有屏幕画面，禁止黑屏清空
        ESP_LOGW(kTag, "Quote fetch failed, keeping old screen");
        return;
    }

    // 偶发"只显示两只"：服务器偶发在最后一行中途断开导致解析不全，立即重试一次
    if (static_cast<int>(quotes.size()) < cfg_.stock_count) {
        ESP_LOGW(kTag, "Only %d/%d parsed, retrying once", (int)quotes.size(),
                 cfg_.stock_count);
        std::vector<StockQuote> retry;
        if (fetcher.Fetch(cfg_, retry)) {
            quotes = std::move(retry);
        }
    }

    // 按配置顺序补齐缺失的股票为占位（valid=false），保证界面始终显示所有配置标的，
    // 即使某只偶发解析失败也不会"缺一行"（占位只显示名称，价格/涨幅留空）
    std::vector<StockQuote> ordered;
    ordered.reserve(static_cast<size_t>(cfg_.stock_count));
    for (int i = 0; i < cfg_.stock_count; ++i) {
        auto it = std::find_if(quotes.begin(), quotes.end(), [&](const StockQuote& q) {
            return q.code == cfg_.stocks[i].code;
        });
        if (it != quotes.end()) {
            ordered.push_back(*it);
        } else {
            StockQuote q;
            q.name = cfg_.stocks[i].name;
            q.code = cfg_.stocks[i].code;
            ordered.push_back(q);  // valid=false 占位
            ESP_LOGW(kTag, "Stock[%d] %s (%s) missing, show placeholder", i,
                     cfg_.stocks[i].name.c_str(), cfg_.stocks[i].code.c_str());
        }
    }
    quotes = std::move(ordered);

    // 联网成功：清除断网提示标记（下次断网可再次提示）
    g_net_error_shown = 0;

    // 名称为空的标的：用接口返回名称（GBK→UTF-8）自动补全，并保存到 NVS，
    // 这样下次进入配置页面也能显示股票名称
    bool name_filled = false;
    for (size_t i = 0; i < quotes.size(); ++i) {
        StockQuote& q = quotes[i];
        if (q.name_gbk.empty()) continue;
        for (int j = 0; j < cfg_.stock_count; ++j) {
            if (q.code == cfg_.stocks[j].code && cfg_.stocks[j].name.empty()) {
                cfg_.stocks[j].name = GbkToUtf8(q.name_gbk);
                q.name = cfg_.stocks[j].name;
                if (!cfg_.stocks[j].name.empty()) {
                    name_filled = true;
                    ESP_LOGI(kTag, "Auto-filled name for %s: '%s'", q.code.c_str(),
                             cfg_.stocks[j].name.c_str());
                }
                break;
            }
        }
    }
    if (name_filled) {
        ESP_LOGI(kTag, "Auto-filled stock names, saving config");
        StockConfigStore::Instance().Save(cfg_);
    }

    // 价格告警判定
    for (size_t i = 0; i < quotes.size() && i < static_cast<size_t>(cfg_.stock_count); ++i) {
        alerts_.UpdatePrice(static_cast<int>(i), cfg_.stocks[i], quotes[i].price);
    }

    // 交易日 9:30 / 当天首次执行全屏刷新（清理残影）；其余时段普通全刷
    const int today = t.year * 10000 + t.month * 100 + t.mday;
    const bool daily_full = (g_daily_full_day != today) || (t.hour == 9 && t.minute == 30);

    // 需求：定时/按键刷新都不检查价格是否变化，直接拉取行情并刷新屏幕。
    // （已移除"内容无变化跳过刷新"逻辑；墨水屏寿命由刷新间隔与 EPD 90s 节流保护）

    MainUiContext ctx;
    ctx.cfg = &cfg_;
    ctx.quotes = &quotes;
    ctx.alerts = &alerts_;
    ctx.battery = batt;
    ctx.wifi_connected = true;
    ctx.time_valid = t.valid;
    ctx.hour = t.hour;
    ctx.minute = t.minute;
    ctx.month = t.month;
    ctx.mday = t.mday;

    ui_.DrawMain(ctx, daily_full || effective_force, effective_force);
    if (daily_full) {
        g_daily_full_day = today;
    }
    g_pending_force_refresh = false;  // 已成功重绘，清除待强制刷新标记
    if (batt.valid) {
        g_last_batt_percent = batt.percent;
    }
}

void StockApp::MaybeShowBattery(const TimeInfo& t) {
    BatterySnapshot batt = battery_.Sample(hw_.Charge());
    beeper_.SetMute(batt.low_protect);
    if (batt.low_protect) {
        ESP_LOGW(kTag, "Low voltage protection active, skip battery display");
        return;
    }
    if (!batt.valid) {
        return;
    }

    // 防"不停刷新"：电量页仅当 ① 电量变化≥1% 且 ② 距上次绘制≥30 分钟 时才重绘
    // （墨水屏双稳态，相同内容无需刷新；避免每 20 分钟电池唤醒都刷一次屏）
    const int now_mod = t.hour * 60 + t.minute;
    const bool changed =
        (g_last_batt_percent < 0) ||
        (abs(static_cast<int>(batt.percent) - g_last_batt_percent) >= 1);
    const bool interval_ok =
        (g_last_batt_draw_mod < 0) ||
        ((now_mod - g_last_batt_draw_mod + 1440) % 1440 >= 30);
    if (changed && interval_ok) {
        g_last_batt_percent = batt.percent;
        g_last_batt_draw_mod = now_mod;
        ui_.DrawBatteryPage(batt, t.valid, t.hour, t.minute);
    } else {
        ESP_LOGI(kTag, "Battery unchanged/too soon, skip refresh (%u%%)",
                 batt.percent);
    }
}

void StockApp::RunAlertLoop() {
    ESP_LOGI(kTag, "Alert active, entering light-sleep blink loop");
    // 告警期间暂停深度睡眠，维持轻睡眠；先关闭 WiFi 以降低功耗
    network_.Shutdown();
    while (alerts_.IsAlertActive()) {
        // 唤醒后立即检查按键（放在 LED 闪烁之前）：用户短按 GPIO0 从轻睡唤醒时，
        // 若先执行 BlinkLedTick（LED 亮 300ms），用户可能已松开导致 IsButtonPressed 漏检，
        // 从而按键无法停止 LED 闪烁。
        if (Scheduler::IsButtonPressed()) {
            const int64_t held = Scheduler::MeasureButtonHoldMs();
            if (held >= 3000) {
                alerts_.ClearAlert();
                RunConfigMode();
                return;
            }
            alerts_.ClearAlert();
            ESP_LOGI(kTag, "Button clears alert");
            break;
        }

        // LED 每 3 秒周期性闪烁一拍
        alerts_.BlinkLedTick();

        // 10 分钟超时自动停止
        if (alerts_.IsTimeout()) {
            ESP_LOGI(kTag, "Alert timeout, clearing");
            alerts_.ClearAlert();
            break;
        }

        // 轻睡眠 3 秒（RTC 倒计时硬件唤醒 + 按键 GPIO 唤醒）
        scheduler_.EnterLightSleepForAlert();
    }
    alerts_.ClearAlert();
}

void StockApp::RunConfigMode() {
    ESP_LOGI(kTag, "Entering config mode: AP %s", kApSsid);

    config_saved_.store(false);
    alerts_.ClearAlert();
    if (hw_.Power()) {
        hw_.Power()->SetLedMode(BoardPowerBsp::LedMode::HoldOff);
    }

    // 断开 STA，开启热点 ESP32
    network_.DisconnectStation();
    network_.StartAp(kApSsid, kApPass);

    auto& server = ConfigServer::Instance();
    server.Start();
    ui_.DrawConfigMode(kApSsid, kApPass);

    // 配置模式主循环：等待保存或 10 分钟无操作 / 再次长按退出
    while (true) {
        if (config_saved_.load()) {
            ESP_LOGI(kTag, "Config saved, exiting config mode");
            break;
        }
        if (server.IsIdleTimeout()) {
            ESP_LOGI(kTag, "Config mode idle 10min, auto close");
            break;
        }
        if (Scheduler::IsButtonPressed()) {
            const int64_t held = Scheduler::MeasureButtonHoldMs();
            if (held >= 3000) {
                ESP_LOGI(kTag, "Long press exits config mode");
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    server.Stop();
    network_.StopAp();
    network_.Shutdown();

    // 重新加载配置（若已保存）
    if (config_saved_.load()) {
        cfg_ = StockConfigStore::Instance().Load();
    }

    // 配置完成后：立即恢复行情监测并强制刷新屏幕（无论是否交易时段）。
    // 若本次网络未就绪导致刷新失败，g_pending_force_refresh 保持置位，
    // 后续唤醒会继续强制重绘直至成功
    g_pending_force_refresh = true;
    TimeInfo t = scheduler_.GetTime();
    if (t.valid) {
        DoStockUpdate(t, true /* force */);
    }
}

void StockApp::WaitForPotentialConfig(int timeout_ms) {
    ESP_LOGI(kTag, "Button wake: stay awake %d s for possible config long-press",
             timeout_ms / 1000);
    const int64_t start = esp_timer_get_time() / 1000;
    while ((esp_timer_get_time() / 1000 - start) < timeout_ms) {
        if (Scheduler::IsButtonPressed()) {
            const int64_t held = Scheduler::MeasureButtonHoldMs();
            if (held >= 3000) {
                ESP_LOGI(kTag, "Long press during stay-awake: entering config mode");
                RunConfigMode();
                return;
            }
            // 短按：清除告警
            if (alerts_.IsAlertActive()) {
                alerts_.ClearAlert();
                ESP_LOGI(kTag, "Short press during stay-awake: alert cleared");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(kTag, "Stay-awake window over, proceeding to sleep");
}

void StockApp::EnterLowBatteryProtection(const BatterySnapshot& batt) {
    ESP_LOGW(kTag, "Low battery %u%%, entering protection deep sleep (charge to wake)",
             batt.percent);
    // 关闭所有功能：断开 WiFi、清除告警、LED 熄灭
    network_.Shutdown();
    alerts_.ClearAlert();
    if (hw_.Power()) {
        hw_.Power()->SetLedMode(BoardPowerBsp::LedMode::HoldOff);
    }
    // 绘制低电量页（股票信息布局 + 顶部"低电量"横幅）
    ui_.DrawLowBattery(&cfg_, batt);
    // 进入深睡：无定时唤醒、无按键唤醒，仅充电检测可唤醒
    scheduler_.EnterLowBatterySleep();
    // 不会返回
}

void StockApp::SleepToNextWake() {
    const int64_t prep_start_ms = esp_timer_get_time() / 1000;
    ESP_LOGW(kTag, "SleepToNextWake begin");
    // 关闭网络与告警资源
    network_.Shutdown();
    if (alerts_.IsAlertActive()) {
        alerts_.ClearAlert();
    }

    // 停用外部 RTC 闹钟（定时唤醒改用 ESP32 内部 RTC 定时器，
    // 避免依赖 I2C 操作导致的卡死/唤醒不可靠问题）
    scheduler_.DisarmAlarm();

    TimeInfo t = scheduler_.GetTime();

    // 记录本次深睡开始时的 esp_timer 时间（秒，跨深睡连续），供唤醒后区分定时/按键唤醒
    g_sleep_start_s = static_cast<int32_t>(esp_timer_get_time() / 1000000);

    // 全刷计数跨天重置
    if (t.valid) {
        const int today = t.year * 10000 + t.month * 100 + t.mday;
        if (g_daily_full_day != 0 && g_daily_full_day != today) {
            // 新的一天，等待下一次 9:30 全刷
            g_daily_full_day = 0;
        }
    }

    // 进入深睡前确保 EPD 刷新完全结束（最多 25 秒），避免"刷一半断电"的空白屏
    epd_.WaitForRefreshDone(25000);

#ifdef STOCK_LOWPOWER_DEBUG
    // 低功耗调试：按配置的刷新间隔定时唤醒（默认 5 分钟）
    int64_t wake_us = static_cast<int64_t>(cfg_.refresh_interval_min) * 60LL * 1000 * 1000;
    scheduler_.EnterDeepSleep(wake_us);
#else
    // 正式调度：按"下一个有意义的时间点"定时唤醒，避免非交易时段频繁唤醒：
    //   - 交易日盘中：每 refresh_interval_min 分钟唤醒刷新（9:30-11:45 / 13:00-15:15）
    //   - 开盘前(9:30 前)：睡到 9:30
    //   - 午休(11:45-13:00)：睡到 13:00
    //   - 收盘后(15:15 后)/周五 15:15 后/周末：睡到下一交易日 9:30
    int64_t wake_us = static_cast<int64_t>(cfg_.refresh_interval_min) * 60LL * 1000 * 1000;
    if (t.valid) {
        const int dow = t.wday;   // tm_wday: 0=周日
        const int mod = t.MinutesOfDay();
        const int kMorningStart = 9 * 60 + 30;
        const int kMorningEnd = 11 * 60 + 45;
        const int kAfternoonStart = 13 * 60;
        const int kAfternoonEnd = 15 * 60 + 15;
        const int interval = cfg_.refresh_interval_min;

        struct tm cur = {};
        cur.tm_year = t.year - 1900;
        cur.tm_mon = t.month - 1;
        cur.tm_mday = t.mday;
        cur.tm_hour = t.hour;
        cur.tm_min = t.minute;
        cur.tm_sec = t.second;
        mktime(&cur);

        struct tm next = cur;
        bool found = false;
        const bool weekday = (dow >= 1 && dow <= 5);

        if (weekday) {
            if (mod < kMorningStart) {
                // 开盘前 → 9:30
                next.tm_hour = 9; next.tm_min = 30; next.tm_sec = 0;
                found = true;
            } else if (mod < kMorningEnd) {
                // 上午盘中 → 下一个 interval 分钟点；已过最后一点则午休睡到 13:00
                // （11:30 闭市补刷在交易时段内作为普通盘中刷新自动发生）
                const int nxt = ((mod / interval) + 1) * interval;
                if (nxt < kMorningEnd) {
                    next.tm_hour = nxt / 60; next.tm_min = nxt % 60; next.tm_sec = 0;
                    found = true;
                } else {
                    next.tm_hour = 13; next.tm_min = 0; next.tm_sec = 0;
                    found = true;
                }
            } else if (mod < kAfternoonStart) {
                // 午休 → 13:00
                next.tm_hour = 13; next.tm_min = 0; next.tm_sec = 0;
                found = true;
            } else if (mod < kAfternoonEnd) {
                // 下午盘中 → 下一个 interval 分钟点；已过最后一点则睡到下一交易日 9:30
                // （15:00 闭市补刷在交易时段内作为普通盘中刷新自动发生）
                const int nxt = ((mod / interval) + 1) * interval;
                if (nxt < kAfternoonEnd) {
                    next.tm_hour = nxt / 60; next.tm_min = nxt % 60; next.tm_sec = 0;
                    found = true;
                } else {
                    found = false;
                }
            }
            // mod >= kAfternoonEnd（15:15 后）→ found=false → 下一交易日 9:30
        }

        if (!found) {
            // 下一交易日 9:30（周五 15:15 后/周末 → 下周一；其余 → 次日）
            next = cur;
            for (int i = 0; i < 8; ++i) {
                next.tm_mday += 1;
                next.tm_hour = 9; next.tm_min = 30; next.tm_sec = 0;
                mktime(&next);
                if (next.tm_wday >= 1 && next.tm_wday <= 5) {
                    break;
                }
            }
            found = true;
        }
        mktime(&next);

        const int64_t diff_s = static_cast<int64_t>(mktime(&next)) -
                               static_cast<int64_t>(mktime(&cur));
        if (diff_s > 0) {
            wake_us = diff_s * 1000000LL;
            char buf[32];
            strftime(buf, sizeof(buf), "%m-%d %H:%M", &next);
            ESP_LOGI(kTag, "Next wake: %s (%lld s)", buf, static_cast<long long>(diff_s));
        } else {
            ESP_LOGW(kTag, "Next wake target in past, use %d min", interval);
        }
    }
    ESP_LOGW(kTag, "SleepToNextWake: sleep prep took %lld ms, entering deep sleep",
             (long long)(esp_timer_get_time() / 1000 - prep_start_ms));
    scheduler_.EnterDeepSleep(wake_us);
#endif
}

}  // namespace stock
