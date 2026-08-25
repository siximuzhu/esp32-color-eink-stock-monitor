#include "epd_controller.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "custom_lcd_display.h"

namespace stock {

static const char* kTag = "StockEpd";

void EpdController::Init(CustomLcdDisplay* display) {
    display_ = display;
    if (display_) {
        width_ = display_->GetFBWidth();
        height_ = display_->GetFBHeight();
    }
    // 由应用接管刷新时机，停止内部异步刷新任务
    if (display_) {
        display_->StopAsyncRefreshTask();
    }
    last_refresh_us_ = esp_timer_get_time();
    last_stock_refresh_us_ = 0;
}

uint8_t* EpdController::Fb() const {
    return display_ ? display_->GetFramebuffer() : nullptr;
}

bool EpdController::IsRefreshBusy() const {
    if (!display_) return false;
    return display_->IsManualRefreshBusy();
}

bool EpdController::RequestRefresh(bool force_full, bool is_stock) {
    if (!display_) return false;
    if (IsRefreshBusy()) {
        ESP_LOGW(kTag, "Refresh rejected: refresh in progress");
        return false;
    }

    if (is_stock) {
        const int64_t now = esp_timer_get_time();
        if (last_stock_refresh_us_ != 0 && (now - last_stock_refresh_us_) < kStockRefreshIntervalUs) {
            ESP_LOGW(kTag, "Stock refresh rejected: <90s since last");
            return false;
        }
    }

    // 四色屏只有全刷（无局刷），直接执行全屏刷新
    (void)force_full;
    return DoRefresh();
}

bool EpdController::DailyFullRefresh() {
    if (!display_) return false;
    if (IsRefreshBusy()) {
        ESP_LOGW(kTag, "Daily full refresh rejected: refresh in progress");
        return false;
    }
    return DoRefresh();
}

bool EpdController::DoRefresh() {
    const int64_t now = esp_timer_get_time();
    // 四色屏 RefreshPartial 已退化为全刷，统一走全刷，保证红/黄颜色正确
    bool ok = display_->RefreshFull();
    if (ok) {
        last_refresh_us_ = now;
        last_stock_refresh_us_ = now;
        ESP_LOGI(kTag, "FULL refresh done");
    }
    return ok;
}

bool EpdController::WaitForRefreshDone(uint32_t timeout_ms) {
    if (!display_) return true;
    // 同步全刷（RefreshFull）返回即表示刷新已完成；此处仅作为异步/异常路径的保险，
    // 用软件刷新标志（IsManualRefreshBusy）判断——它会在刷新完成后立即清除。
    // 注意不要在这里读取 BUSY 引脚：EPD_TurnOnDisplay 末尾已执行 EPD_PowerOff（断电），
    // 断电后 BUSY 悬空读到 0 会被误判为"刷新忙"，导致进入深睡前无故等待超时。
    const int64_t start = esp_timer_get_time() / 1000;
    while (display_->IsManualRefreshBusy()) {
        if ((esp_timer_get_time() / 1000 - start) >= static_cast<int64_t>(timeout_ms)) {
            ESP_LOGW(kTag, "Wait refresh done timeout after %u ms", timeout_ms);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return true;
}

}  // namespace stock
