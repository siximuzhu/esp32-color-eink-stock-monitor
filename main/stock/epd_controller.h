/**
 * @file epd_controller.h
 * @brief 四色墨水屏刷新管控（屏幕寿命保护）
 *
 * 说明：SSD2683 四色屏**只有全刷、没有局刷**（RefreshPartial 已退化为全刷，
 * 且局刷会把 2bpp 降为 1bpp 丢失红/黄颜色）。实测全刷一次约 15 秒。
 *
 * - 全局刷新互斥锁：刷新进行中（约 15s）拒绝新刷新请求
 * - 正常行情模式：任意两次行情数据刷新最小间隔 90 秒
 * - 交易日 9:30 执行一次全屏刷新
 * - 每次刷新结束由驱动自动执行墨水屏休眠 + 关闭屏幕驱动电源
 */
#ifndef STOCK_EPD_CONTROLLER_H
#define STOCK_EPD_CONTROLLER_H

#include <cstdint>

class CustomLcdDisplay;

namespace stock {

constexpr int64_t kStockRefreshIntervalUs = 90LL * 1000 * 1000;  // 90 秒

class EpdController {
public:
    EpdController() = default;

    void Init(CustomLcdDisplay* display);

    // 帧缓冲（2bpp 语义，供 rawdraw 直接绘制）
    uint8_t* Fb() const;
    int W() const { return width_; }
    int H() const { return height_; }

    // 是否正处于刷新中（互斥锁状态）
    bool IsRefreshBusy() const;

    // 请求一次全屏刷新（四色屏只有全刷）。
    //  force_full=true  : 强制全屏刷新（语义标记，四色屏始终全刷）
    //  is_stock=true    : 视为行情数据刷新，受 90 秒最小间隔约束
    // 返回 true 表示已触发刷新，false 表示被节流/互斥拒绝
    bool RequestRefresh(bool force_full, bool is_stock);

    // 交易日 9:30 全屏刷新（忽略 90s 节流，但受互斥锁约束）
    bool DailyFullRefresh();

    // 每日全刷标记管理
    bool IsDailyFullDone() const { return daily_full_done_; }
    void MarkDailyFullDone() { daily_full_done_ = true; }
    void ResetDailyFull() { daily_full_done_ = false; }

    // 等待 EPD 硬件刷新完全结束（BUSY 释放），最多 timeout_ms。
    // 用于进入深睡前确保刷新完成，避免"刷一半断电"导致的空白屏。
    bool WaitForRefreshDone(uint32_t timeout_ms);

private:
    bool DoRefresh();

    CustomLcdDisplay* display_ = nullptr;
    int width_ = 400;
    int height_ = 300;

    int64_t last_refresh_us_ = 0;
    int64_t last_stock_refresh_us_ = 0;
    bool daily_full_done_ = false;
};

}  // namespace stock

#endif  // STOCK_EPD_CONTROLLER_H
