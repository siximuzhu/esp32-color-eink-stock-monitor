/**
 * @file stock_ui.h
 * @brief 行情/状态界面渲染（基于 rawdraw 2bpp 四色帧缓冲）
 *
 * - 主页面：股票名称、当前价格、上涨/下跌预警价、当日涨跌幅、电量、网络状态
 * - 触发告警的股票文字标红
 * - 网络异常、配置模式、电量等独立页面
 */
#ifndef STOCK_STOCK_UI_H
#define STOCK_STOCK_UI_H

#include <string>
#include <vector>

#include "battery.h"
#include "stock_config.h"
#include "stock_data.h"

namespace stock {

class EpdController;
class AlertManager;

// 主页面绘制所需上下文
struct MainUiContext {
    const TerminalConfig* cfg = nullptr;
    const std::vector<StockQuote>* quotes = nullptr;
    const AlertManager* alerts = nullptr;
    BatterySnapshot battery;
    bool wifi_connected = false;
    bool time_valid = false;
    int hour = 0;
    int minute = 0;
    int month = 0;
    int mday = 0;
};

class StockUi {
public:
    void Init(EpdController* epd);

    // 主行情页
    void DrawMain(const MainUiContext& ctx, bool force_full, bool force = false);

    // 电量页（非交易时段每 20 分钟展示）
    void DrawBatteryPage(const BatterySnapshot& batt, bool time_valid, int hour, int minute);

    // 低电量保护页：股票信息布局 + 顶部"低电量"横幅（进入保护深睡前绘制）
    void DrawLowBattery(const TerminalConfig* cfg, const BatterySnapshot& batt);

    // 网络异常提示页（WiFi 断开）
    void DrawNetworkError(bool time_valid, int hour, int minute);

    // 等待网络时间同步页（从未获取到有效时间）
    void DrawWaitingTime();

    // 配置模式页
    void DrawConfigMode(const std::string& ap_ssid, const std::string& ap_pass);

private:
    EpdController* epd_ = nullptr;
};

}  // namespace stock

#endif  // STOCK_STOCK_UI_H
