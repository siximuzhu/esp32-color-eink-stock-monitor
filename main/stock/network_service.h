/**
 * @file network_service.h
 * @brief WiFi 联网 / 配置热点 / NTP 时间同步
 *
 * - 优先连接指定 STA（默认 test），失败按策略重试，断网自动重连
 * - 配置模式：断开 STA，开启热点 ESP32，供手机访问内置网页
 * - NTP 同步北京时间，写入外部 RTC
 */
#ifndef STOCK_NETWORK_SERVICE_H
#define STOCK_NETWORK_SERVICE_H

#include <esp_netif.h>

#include <string>

class RtcPcf8563;

namespace stock {

class NetworkService {
public:
    NetworkService() = default;

    // 初始化事件循环 / netif / wifi（开机调用一次；不启动 WiFi）
    void Init();

    // ---- STA 模式 ----
    // 连接指定 WiFi，timeout_ms 内等到 IP；失败按策略重试。
    // 返回 true 表示已连接。
    bool ConnectStation(const std::string& ssid, const std::string& pass, int timeout_ms);

    bool IsConnected() const { return connected_; }
    bool IsConnecting() const { return connecting_; }
    void DisconnectStation();

    // ---- 配置热点（AP）模式 ----
    bool StartAp(const std::string& ssid, const std::string& pass);
    void StopAp();
    bool IsApActive() const { return ap_active_; }
    std::string ApIp() const { return ap_ip_; }

    // 停止 WiFi（深睡/省电前调用）
    void Shutdown();

    // 是否正在切换/关闭网络（抑制断网自动重连）
    bool IsShuttingDown() const { return shutting_down_; }

    // ---- NTP ----
    // 通过 NTP 同步北京时间；成功则写回外部 RTC 并返回 true
    bool SyncTime(RtcPcf8563* rtc, int timeout_s);

    // 是否正在自动重连
    bool IsReconnecting() const { return reconnecting_; }

private:
    bool inited_ = false;
    bool started_ = false;
    bool connected_ = false;
    bool connecting_ = false;
    bool ap_active_ = false;
    bool shutting_down_ = false;
    bool reconnecting_ = false;
    std::string ap_ip_ = "192.168.4.1";
    esp_netif_t* sta_netif_ = nullptr;
    esp_netif_t* ap_netif_ = nullptr;
};

}  // namespace stock

#endif  // STOCK_NETWORK_SERVICE_H
