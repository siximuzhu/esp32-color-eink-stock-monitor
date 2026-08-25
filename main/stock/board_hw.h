/**
 * @file board_hw.h
 * @brief 板级硬件封装（复用工程既有驱动，不引入原业务逻辑）
 *
 * 统一管理：电源 (BoardPowerBsp)、充电检测 (ChargeStatus)、RTC (RtcPcf8563)、
 * 4 色墨水屏 (CustomLcdDisplay)。由股票行情终端直接构造使用。
 */
#ifndef STOCK_BOARD_HW_H
#define STOCK_BOARD_HW_H

#include <memory>

#include <driver/gpio.h>
#include <driver/i2c_master.h>

class BoardPowerBsp;
class ChargeStatus;
class CustomLcdDisplay;
class RtcPcf8563;

namespace stock {

class BoardHw {
public:
    BoardHw() = default;
    ~BoardHw();

    // 初始化全部硬件，失败返回 false
    bool Init();

    BoardPowerBsp* Power() { return power_.get(); }
    ChargeStatus* Charge() { return charge_status_.get(); }
    RtcPcf8563* Rtc() { return rtc_.get(); }
    CustomLcdDisplay* Display() { return display_; }
    i2c_master_bus_handle_t I2cBus() { return i2c_bus_; }

    // 屏幕尺寸
    int Width() const { return width_; }
    int Height() const { return height_; }

    // 电源轨控制
    void PowerEpdOn();
    void PowerEpdOff();
    void PowerAudioOn();
    void PowerAudioOff();

private:
    void InitI2c();
    void InitPower();
    void InitRtc();
    void InitDisplay();

    std::unique_ptr<BoardPowerBsp> power_;
    std::unique_ptr<ChargeStatus> charge_status_;
    std::unique_ptr<RtcPcf8563> rtc_;
    CustomLcdDisplay* display_ = nullptr;
    i2c_master_bus_handle_t i2c_bus_ = nullptr;

    int width_ = 400;
    int height_ = 300;
};

}  // namespace stock

#endif  // STOCK_BOARD_HW_H
