/**
 * @file config_server.h
 * @brief 配置模式内置网页服务（热点 ESP32 下访问 http://192.168.4.1/）
 *
 * - 配置股票列表、每只股票的【上涨预警价 / 下跌预警价】
 * - 保存后自动写入 NVS 持久化
 * - 配置界面刷新最小间隔 10 秒
 * - 记录最近操作时间，供 10 分钟无操作自动关闭热点
 */
#ifndef STOCK_CONFIG_SERVER_H
#define STOCK_CONFIG_SERVER_H

#include <functional>

#include "esp_http_server.h"

namespace stock {

class ConfigServer {
public:
    static ConfigServer& Instance() {
        static ConfigServer server;
        return server;
    }

    ConfigServer() = default;
    ~ConfigServer();

    // 启动 HTTP 服务（需 AP 已开启）
    bool Start();
    void Stop();

    // 供主循环周期性调用：判断 10 分钟无配置操作超时
    bool IsIdleTimeout() const;
    // 最近一次配置操作时间（ms）
    int64_t LastActivityMs() const;

    // 配置保存回调（保存成功后通知主逻辑关闭热点并重连 WiFi）
    void OnConfigSaved(std::function<void()> cb) { on_config_saved_ = std::move(cb); }

private:
    static esp_err_t HandleGetRoot(httpd_req_t* req);
    static esp_err_t HandlePostSave(httpd_req_t* req);
    static void MarkActivity();

    httpd_handle_t server_ = nullptr;
    std::function<void()> on_config_saved_;
};

}  // namespace stock

#endif  // STOCK_CONFIG_SERVER_H
