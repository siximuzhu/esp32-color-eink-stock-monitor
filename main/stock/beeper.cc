#include "beeper.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "board_hw.h"
#include "codecs/es8311_audio_codec.h"
#include "config.h"

namespace stock {

static const char* kTag = "StockBeeper";

namespace {
constexpr int kSampleRate = 16000;
constexpr float kBeepFreq = 2400.0f;                  // 高频，声音清脆
constexpr int kBeepSamples = kSampleRate * 300 / 1000; // 300ms 每声
constexpr int kGapMs = 200;

// 生成一段正弦波（蜂鸣音）
std::vector<int16_t> MakeTone(int samples) {
    std::vector<int16_t> buf(samples);
    const double step = 2.0 * 3.14159265358979 * kBeepFreq / kSampleRate;
    for (int i = 0; i < samples; ++i) {
        buf[i] = static_cast<int16_t>(sin(step * i) * 9000.0);
    }
    return buf;
}
}  // namespace

Beeper::~Beeper() {
    // 该终端在每次任务后进入深度睡眠（芯片复位），StockApp 静态实例不会在
    // 运行期析构；此处不显式 delete，避免 codec 已关闭(dev_=null)后析构崩溃。
    codec_ = nullptr;
}

void Beeper::Init(BoardHw* hw) {
    hw_ = hw;
    inited_ = true;
}

void Beeper::EnsureCodec() {
    if (codec_ || !hw_) return;
    auto* bus = hw_->I2cBus();
    if (!bus) return;

    // 与板级初始化一致的参数
    auto* codec = new Es8311AudioCodec(bus,
                                       I2C_NUM_0,
                                       kSampleRate,
                                       kSampleRate,
                                       AUDIO_I2S_GPIO_MCLK,
                                       AUDIO_I2S_GPIO_BCLK,
                                       AUDIO_I2S_GPIO_WS,
                                       AUDIO_I2S_GPIO_DOUT,
                                       AUDIO_I2S_GPIO_DIN,
                                       AUDIO_CODEC_PA_PIN,
                                       AUDIO_CODEC_ES8311_ADDR);
    codec_ = codec;
}

void Beeper::BeepTwice() {
    if (mute_ || !inited_) {
        ESP_LOGW(kTag, "Beep muted or not inited");
        return;
    }
    EnsureCodec();
    auto* codec = static_cast<Es8311AudioCodec*>(codec_);
    if (!codec) return;

    // 打开音频电源
    if (hw_) {
        hw_->PowerAudioOn();
    }

    // 启动编解码并输出两声"滴"（重新打开 codec 以恢复掉电后的寄存器配置）
    codec->Start();
    codec->SetOutputVolume(55);

    std::vector<int16_t> tone = MakeTone(kBeepSamples);

    codec->OutputData(tone);
    vTaskDelay(pdMS_TO_TICKS(kGapMs));
    codec->OutputData(tone);
    vTaskDelay(pdMS_TO_TICKS(50));

    // 关闭输出（释放 codec 设备，下次重新初始化）与音频电源
    codec->EnableOutput(false);
    codec->EnableInput(false);
    if (hw_) {
        hw_->PowerAudioOff();
    }
    ESP_LOGI(kTag, "Beep done");
}

}  // namespace stock
