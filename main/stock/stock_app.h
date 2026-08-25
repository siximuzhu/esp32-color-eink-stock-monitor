/**
 * @file stock_app.h
 * @brief 低功耗股票行情终端 - 主逻辑（复用硬件驱动，不含原业务逻辑）
 */
#ifndef STOCK_STOCK_APP_H
#define STOCK_STOCK_APP_H

#include <atomic>

#include "alert_manager.h"
#include "battery.h"
#include "beeper.h"
#include "board_hw.h"
#include "epd_controller.h"
#include "network_service.h"
#include "scheduler.h"
#include "stock_config.h"
#include "stock_ui.h"

namespace stock {

class StockApp {
public:
    static StockApp& Instance();
    ~StockApp();

    StockApp(const StockApp&) = delete;
    StockApp& operator=(const StockApp&) = delete;

    // 主入口：初始化硬件后处理一次唤醒，随后进入深睡/配置模式/告警循环
    void Run();

private:
    StockApp() = default;

    void Init();
    void HandleButtonWake();
    void HandleScheduledWake();
    void DoStockUpdate(const TimeInfo& t, bool force = false);
    void MaybeShowBattery(const TimeInfo& t);
    void RunAlertLoop();
    void RunConfigMode();
    void SleepToNextWake();
    void WaitForPotentialConfig(int timeout_ms);
    void EnterLowBatteryProtection(const BatterySnapshot& batt);
    void EnterDeepSleep();

    BoardHw hw_;
    EpdController epd_;
    StockUi ui_;
    AlertManager alerts_;
    Battery battery_;
    Beeper beeper_;
    Scheduler scheduler_;
    NetworkService network_;
    TerminalConfig cfg_;
    std::atomic<bool> config_saved_{false};
    bool inited_ = false;
};

}  // namespace stock

#endif  // STOCK_STOCK_APP_H
