/**
 * @file beeper.h
 * @brief 蜂鸣器/提示音（复用 ES8311 音频编解码驱动输出两声"滴滴"）
 *
 * 低电压保护生效时禁止输出蜂鸣音。
 */
#ifndef STOCK_BEEPER_H
#define STOCK_BEEPER_H

namespace stock {

class BoardHw;

class Beeper {
public:
    Beeper() = default;
    ~Beeper();

    // 传入板级硬件句柄（用于获取 I2C 总线与音频电源控制）
    void Init(BoardHw* hw);

    // 低电压保护下禁止发声
    void SetMute(bool mute) { mute_ = mute; }

    // 播放"滴滴"两声（约 1s 内完成，失败静默跳过）
    void BeepTwice();

private:
    void EnsureCodec();

    BoardHw* hw_ = nullptr;
    void* codec_ = nullptr;  // Es8311AudioCodec*
    bool inited_ = false;
    bool mute_ = false;
};

}  // namespace stock

#endif  // STOCK_BEEPER_H
