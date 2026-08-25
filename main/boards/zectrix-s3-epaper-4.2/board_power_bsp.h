#ifndef __BOARD_POWER_BSP_H__
#define __BOARD_POWER_BSP_H__

#include <atomic>
#include <cstdint>

class ChargeStatus;

class BoardPowerBsp {
public:
    // LED driving mode (LED = GPIO_NUM_3).
    enum class LedMode : uint8_t {
        Auto = 0,   // default: charge / activity patterns
        HoldOff,    // keep LED off
        Blink,      // blink with configurable on/off periods
        Manual,     // leave GPIO alone so the app drives it directly
    };

private:
    const int epdPowerPin_;
    const int audioPowerPin_;
    const int audioAmpPin_;
    const int vbatPowerPin_;
    ChargeStatus* charge_status_ = nullptr;
    std::atomic<bool> led_override_enabled_{false};
    std::atomic<bool> led_override_blink_{false};
    std::atomic<bool> led_override_phase_{false};
    std::atomic<int> led_activity_pulses_{0};
    std::atomic<int> led_mode_{static_cast<int>(LedMode::HoldOff)};
    std::atomic<uint32_t> led_on_ms_{500};
    std::atomic<uint32_t> led_off_ms_{500};

    static void PowerLedTask(void *arg);

public:
    BoardPowerBsp(int epdPowerPin, int audioPowerPin, int audioAmpPin, int vbatPowerPin,
                  ChargeStatus* charge_status);
    ~BoardPowerBsp();
    void PowerEpdOn();
    void PowerEpdOff();
    void PowerAudioOn();
    void PowerAudioOff();
    void PowerAmpOn();
    void PowerAmpOff();
    void VbatPowerOn();
    void VbatPowerOff();
    void SetFactoryLedOverride(bool enabled, bool blink);
    void FlashActivityLed();
    // New LED control (used by the stock-ticker app).
    void SetLedMode(LedMode mode);
    void SetLedBlinkPeriod(uint32_t on_ms, uint32_t off_ms);
};

#endif
