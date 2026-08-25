/**
 * @file stock_config.h
 * @brief 股票行情终端 - 配置结构体与 NVS 持久化
 *
 * 复用了工程既有硬件驱动，业务配置独立存储于 NVS 命名空间 "stock_cfg"。
 */
#ifndef STOCK_CONFIG_H
#define STOCK_CONFIG_H

#include <cstdint>
#include <string>

namespace stock {

// 允许配置的最大股票条目数（界面防溢出）
constexpr int kMaxStocks = 6;

// 默认 WiFi 目标（用户未在配置页设置时使用）
constexpr const char* kDefaultWifiSsid = "test";
constexpr const char* kDefaultWifiPass = "12345678";

// 配置热点
constexpr const char* kApSsid = "ESP32";
constexpr const char* kApPass = "12345678";

// 单只股票配置
struct StockConfig {
    std::string name;      // 股票名称（UTF-8，用于界面显示）
    std::string code;      // 行情代码，如 "sz000063"
    float up_alert = 0.0f;   // 上涨预警价，<=0 表示不启用
    float down_alert = 0.0f; // 下跌预警价，<=0 表示不启用

    bool HasUpAlert() const { return up_alert > 0.0f; }
    bool HasDownAlert() const { return down_alert > 0.0f; }
};

// 终端整体配置
struct TerminalConfig {
    std::string wifi_ssid = kDefaultWifiSsid;
    std::string wifi_pass = kDefaultWifiPass;
    int stock_count = 0;
    StockConfig stocks[kMaxStocks];
    bool time_synced = false;  // 是否曾从网络同步到有效时间
    int refresh_interval_min = 5;  // 行情刷新/唤醒间隔（分钟），网页可配置（默认 5 分钟）
};

class StockConfigStore {
public:
    static StockConfigStore& Instance();

    void Init();
    TerminalConfig Load();
    void Save(const TerminalConfig& cfg);

    // 便捷读取
    TerminalConfig Get() const { return cfg_; }

    // 时间同步标记
    bool IsTimeSynced() const { return cfg_.time_synced; }
    void MarkTimeSynced(bool synced);

private:
    StockConfigStore() = default;
    TerminalConfig cfg_;
    bool inited_ = false;
};

}  // namespace stock

#endif  // STOCK_CONFIG_H
