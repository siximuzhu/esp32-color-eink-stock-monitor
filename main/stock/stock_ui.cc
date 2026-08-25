#include "stock_ui.h"

#include <cstdio>
#include <cstring>

#include "alert_manager.h"
#include "epd_controller.h"
#include "font_zectrix.h"
#include "rawdraw/rawdraw.h"
#include "rawdraw/font_engine.h"

LV_FONT_DECLARE(SourceHanSansSC_Regular_slim);
LV_FONT_DECLARE(SourceHanSansSC_Medium_slim);

namespace stock {

namespace {
constexpr int kWidth = 400;
constexpr int kHeight = 300;
// 颜色
const auto kBlack = rawdraw::BLACK;
const auto kWhite = rawdraw::WHITE;
const auto kRed = rawdraw::RED;

const lv_font_t* kFont = &SourceHanSansSC_Regular_slim;
const lv_font_t* kFontMed = &SourceHanSansSC_Medium_slim;

std::string FormatPrice(float v) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(v));
    return buf;
}

std::string FormatPct(float v) {
    char buf[16];
    if (v > 0.0f) {
        snprintf(buf, sizeof(buf), "+%.2f%%", static_cast<double>(v));
    } else {
        snprintf(buf, sizeof(buf), "%.2f%%", static_cast<double>(v));
    }
    return buf;
}

rawdraw::Color ChangeColor(float pct) {
    if (pct > 0.01f) return kRed;  // 上涨：红
    return kBlack;                 // 下跌/平：黑
}

}  // namespace

void StockUi::Init(EpdController* epd) {
    epd_ = epd;
}

void StockUi::DrawMain(const MainUiContext& ctx, bool force_full, bool force) {
    if (!epd_) return;
    uint8_t* fb = epd_->Fb();
    if (!fb) return;

    rawdraw::Clear(fb, kWidth, kHeight, kWhite);

    // ---- 顶部：左上最后刷新时间，右上电量 ----
    rawdraw::DrawRect(fb, kWidth, {0, 0, kWidth, 30}, kWhite);
    if (ctx.time_valid) {
        char time_buf[24];
        snprintf(time_buf, sizeof(time_buf), "%d月%d日 %02d:%02d", ctx.month, ctx.mday,
                 ctx.hour, ctx.minute);
        rawdraw::DrawText(fb, kWidth, 8, 8, time_buf, kFont, kBlack, kHeight);
    }
    char batt_buf[16];
    if (ctx.battery.valid) {
        snprintf(batt_buf, sizeof(batt_buf), "%u%%", ctx.battery.percent);
    } else {
        snprintf(batt_buf, sizeof(batt_buf), "--");
    }
    rawdraw::DrawText(fb, kWidth, 368, 8, batt_buf, kFont, kBlack, kHeight);
    rawdraw::DrawHLine(fb, kWidth, 30, 0, kWidth - 1, kBlack);

    // ---- 股票行：名称/价格/涨幅 Medium 大号；文字在行内垂直居中 ----
    const int row_h = 42;
    const int top = 36;
    int shown = 0;
    if (ctx.quotes) {
        for (size_t i = 0; i < ctx.quotes->size() && shown < kMaxStocks; ++i, ++shown) {
            const StockQuote& q = (*ctx.quotes)[i];
            const int ry = top + shown * row_h;
            const bool alerting = ctx.alerts && ctx.alerts->IsStockAlerting(static_cast<int>(i));
            const auto name_color = alerting ? kRed : kBlack;
            const auto price_color = alerting ? kRed : kBlack;

            // Medium 24px 在 42px 行内垂直居中：y = ry + (42-24)/2 = ry + 9
            const int ty = ry + 9;
            rawdraw::DrawText(fb, kWidth, 8, ty, q.name.c_str(), kFontMed, name_color, kHeight);

            // 有效数据才显示价格与涨幅；解析失败的占位行只显示名称
            if (q.valid) {
                rawdraw::DrawText(fb, kWidth, 190, ty, FormatPrice(q.price).c_str(), kFontMed,
                                  price_color, kHeight);
                rawdraw::DrawText(fb, kWidth, 300, ty, FormatPct(q.change_pct).c_str(), kFontMed,
                                  ChangeColor(q.change_pct), kHeight);
            }

            // 行分隔线（每只股票下面都画，含最后一只）
            rawdraw::DrawHLine(fb, kWidth, ry + row_h - 1, 0, kWidth - 1, kBlack);
        }
    }

    // 无数据时的占位
    if (shown == 0) {
        rawdraw::DrawText(fb, kWidth, 8, 150, "暂无行情数据", kFont, kBlack, kHeight);
    }

    // ---- 告警指示：显示在顶部日期栏中间（与日期时间同栏、同字号）----
    if (ctx.alerts && ctx.alerts->IsAlertActive()) {
        const char* kAlert = "告警中";
        const int alert_w = rawdraw::MeasureTextWidth(kAlert, kFont);
        rawdraw::DrawText(fb, kWidth, (kWidth - alert_w) / 2, 8, kAlert, kFont, kRed, kHeight);
    }

    // force=true（配置保存后）绕过 90s 行情节流，立即上屏；正常更新仍受节流
    epd_->RequestRefresh(force_full, !force);
}

void StockUi::DrawBatteryPage(const BatterySnapshot& batt, bool time_valid, int hour, int minute) {
    if (!epd_) return;
    uint8_t* fb = epd_->Fb();
    if (!fb) return;

    rawdraw::Clear(fb, kWidth, kHeight, kWhite);

    rawdraw::DrawText(fb, kWidth, 8, 20, "电量信息", kFontMed, kBlack, kHeight);

    char pct_buf[32];
    snprintf(pct_buf, sizeof(pct_buf), "%u%%", batt.percent);
    rawdraw::DrawText(fb, kWidth, 20, 90, pct_buf, kFontMed, kBlack, kHeight);

    char vol_buf[48];
    snprintf(vol_buf, sizeof(vol_buf), "电压 %.2fV", static_cast<double>(batt.voltage_mv) / 1000.0);
    rawdraw::DrawText(fb, kWidth, 20, 150, vol_buf, kFont, kBlack, kHeight);

    if (batt.charging) {
        rawdraw::DrawText(fb, kWidth, 20, 190, "充电中...", kFont, kRed, kHeight);
    } else if (batt.full) {
        rawdraw::DrawText(fb, kWidth, 20, 190, "已充满", kFont, kBlack, kHeight);
    }
    if (batt.low_protect) {
        rawdraw::DrawText(fb, kWidth, 20, 220, "低电压保护中", kFontMed, kRed, kHeight);
    }

    if (time_valid) {
        char time_buf[16];
        snprintf(time_buf, sizeof(time_buf), "%02d:%02d", hour, minute);
        rawdraw::DrawText(fb, kWidth, 330, 270, time_buf, kFont, kBlack, kHeight);
    }

    epd_->RequestRefresh(false /* partial */, false /* not stock */);
}

void StockUi::DrawLowBattery(const TerminalConfig* cfg, const BatterySnapshot& batt) {
    if (!epd_) return;
    uint8_t* fb = epd_->Fb();
    if (!fb) return;

    rawdraw::Clear(fb, kWidth, kHeight, kWhite);

    // ---- 顶部：低电量横幅（红色，"低电量，请充电"）----
    rawdraw::DrawRect(fb, kWidth, {0, 0, kWidth, 30}, kWhite);
    const char* kLow = "低电量，请充电";
    const int low_w = rawdraw::MeasureTextWidth(kLow, kFont);
    rawdraw::DrawText(fb, kWidth, (kWidth - low_w) / 2, 8, kLow, kFont, kRed, kHeight);
    char batt_buf[16];
    snprintf(batt_buf, sizeof(batt_buf), "%u%%", batt.percent);
    rawdraw::DrawText(fb, kWidth, 368, 8, batt_buf, kFont, kRed, kHeight);
    rawdraw::DrawHLine(fb, kWidth, 30, 0, kWidth - 1, kRed);

    // ---- 股票名称列表（低电量不拉行情，仅显示配置中的名称）----
    const int row_h = 42;
    const int top = 36;
    int shown = 0;
    if (cfg) {
        for (int i = 0; i < cfg->stock_count && shown < kMaxStocks; ++i, ++shown) {
            const int ry = top + shown * row_h;
            const int ty = ry + 9;
            rawdraw::DrawText(fb, kWidth, 8, ty, cfg->stocks[i].name.c_str(), kFontMed,
                              kBlack, kHeight);
            rawdraw::DrawHLine(fb, kWidth, ry + row_h - 1, 0, kWidth - 1, kBlack);
        }
    }
    if (shown == 0) {
        rawdraw::DrawText(fb, kWidth, 8, 150, "暂无股票配置", kFont, kBlack, kHeight);
    }

    // 底部不显示任何提示，仅顶部横幅显示"低电量，请充电"

    epd_->RequestRefresh(true /* full */, false /* not stock */);
}

void StockUi::DrawNetworkError(bool time_valid, int hour, int minute) {
    if (!epd_) return;
    uint8_t* fb = epd_->Fb();
    if (!fb) return;

    rawdraw::Clear(fb, kWidth, kHeight, kWhite);
    rawdraw::DrawText(fb, kWidth, 20, 80, "网络异常", kFontMed, kRed, kHeight);
    rawdraw::DrawText(fb, kWidth, 20, 130, "请检查 WiFi 连接", kFont, kBlack, kHeight);
    rawdraw::DrawText(fb, kWidth, 20, 170, "断网期间不拉取行情", kFont, kBlack, kHeight);

    if (time_valid) {
        char time_buf[16];
        snprintf(time_buf, sizeof(time_buf), "%02d:%02d", hour, minute);
        rawdraw::DrawText(fb, kWidth, 330, 270, time_buf, kFont, kBlack, kHeight);
    }

    epd_->RequestRefresh(false, false);
}

void StockUi::DrawWaitingTime() {
    if (!epd_) return;
    uint8_t* fb = epd_->Fb();
    if (!fb) return;

    rawdraw::Clear(fb, kWidth, kHeight, kWhite);
    rawdraw::DrawText(fb, kWidth, 20, 100, "等待网络时间同步", kFontMed, kBlack, kHeight);
    rawdraw::DrawText(fb, kWidth, 20, 150, "首次联网后将自动校准", kFont, kBlack, kHeight);
    rawdraw::DrawText(fb, kWidth, 20, 190, "未获取有效时间前不拉取行情", kFont, kBlack, kHeight);

    epd_->RequestRefresh(false, false);
}

void StockUi::DrawConfigMode(const std::string& ap_ssid, const std::string& ap_pass) {
    if (!epd_) return;
    uint8_t* fb = epd_->Fb();
    if (!fb) return;

    rawdraw::Clear(fb, kWidth, kHeight, kWhite);
    rawdraw::DrawText(fb, kWidth, 20, 30, "配置模式", kFontMed, kBlack, kHeight);

    char line1[64];
    snprintf(line1, sizeof(line1), "热点: %s", ap_ssid.c_str());
    rawdraw::DrawText(fb, kWidth, 20, 90, line1, kFont, kBlack, kHeight);

    char line2[64];
    snprintf(line2, sizeof(line2), "密码: %s", ap_pass.c_str());
    rawdraw::DrawText(fb, kWidth, 20, 130, line2, kFont, kBlack, kHeight);

    rawdraw::DrawText(fb, kWidth, 20, 180, "手机访问 http://192.168.4.1", kFont, kBlack, kHeight);
    rawdraw::DrawText(fb, kWidth, 20, 220, "配置股票与预警价格", kFont, kBlack, kHeight);
    rawdraw::DrawText(fb, kWidth, 20, 260, "10 分钟无操作自动关闭", kFont, kRed, kHeight);

    epd_->RequestRefresh(true /* full */, false /* not stock */);
}

}  // namespace stock
