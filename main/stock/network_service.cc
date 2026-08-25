#include "network_service.h"

#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>

#include <arpa/inet.h>
#include <cstring>
#include <ctime>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "rtc_pcf8563.h"

namespace stock {

static const char* kTag = "StockNetwork";

// STA 状态事件位
#define STA_GOT_IP_BIT BIT0
#define STA_LOST_IP_BIT BIT1
#define STA_CONNECTED_BIT BIT2

namespace {
EventGroupHandle_t GetStaEvents() {
    static EventGroupHandle_t evt = []() {
        EventGroupHandle_t h = xEventGroupCreate();
        configASSERT(h != nullptr);
        return h;
    }();
    return evt;
}

// 自动重连（断网自动重连，带重试次数限制）
constexpr int kMaxAutoReconnect = 20;
int g_reconnect_count = 0;

void WifiEventHandler(void* arg, esp_event_base_t base, int32_t id, void* data) {
    auto* self = static_cast<NetworkService*>(arg);
    if (base == WIFI_EVENT) {
        switch (id) {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(kTag, "STA started, connecting...");
                esp_wifi_connect();
                break;
            case WIFI_EVENT_STA_CONNECTED:
                ESP_LOGI(kTag, "STA connected");
                xEventGroupSetBits(GetStaEvents(), STA_CONNECTED_BIT);
                g_reconnect_count = 0;
                break;
            case WIFI_EVENT_STA_DISCONNECTED: {
                ESP_LOGW(kTag, "STA disconnected");
                xEventGroupClearBits(GetStaEvents(), STA_GOT_IP_BIT | STA_CONNECTED_BIT);
                if (self->IsApActive() || self->IsShuttingDown()) {
                    // 配置模式 / 正在切换关闭网络：不自动重连 STA
                    return;
                }
                // 断网自动重连（限制次数，避免死循环）
                if (g_reconnect_count < kMaxAutoReconnect) {
                    ++g_reconnect_count;
                    ESP_LOGI(kTag, "Auto reconnect attempt %d", g_reconnect_count);
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    esp_wifi_connect();
                }
                break;
            }
            case WIFI_EVENT_AP_START:
                ESP_LOGI(kTag, "AP started");
                break;
            case WIFI_EVENT_AP_STOP:
                ESP_LOGI(kTag, "AP stopped");
                break;
            default:
                break;
        }
    } else if (base == IP_EVENT) {
        switch (id) {
            case IP_EVENT_STA_GOT_IP: {
                auto* evt = static_cast<ip_event_got_ip_t*>(data);
                ESP_LOGI(kTag, "Got IP: " IPSTR, IP2STR(&evt->ip_info.ip));
                // 从配置模式(APSTA)切回 STA 后，强制默认 netif 为 STA：
                // 否则 lwip 默认路由可能仍指向 AP 接口，公网 TCP connect 会失败
                esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
                if (sta) {
                    esp_netif_set_default_netif(sta);
                }
                xEventGroupSetBits(GetStaEvents(), STA_GOT_IP_BIT | STA_CONNECTED_BIT);
                xEventGroupClearBits(GetStaEvents(), STA_LOST_IP_BIT);
                break;
            }
            case IP_EVENT_STA_LOST_IP:
                ESP_LOGW(kTag, "Lost IP");
                xEventGroupSetBits(GetStaEvents(), STA_LOST_IP_BIT);
                xEventGroupClearBits(GetStaEvents(), STA_GOT_IP_BIT);
                break;
            default:
                break;
        }
    }
}

void WaitForEventLoop() {
    // 若事件循环尚未创建则创建（重复调用返回 INVALID_STATE，忽略）
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(kTag, "esp_event_loop_create_default: %s", esp_err_to_name(err));
    }
}
}  // namespace

void NetworkService::Init() {
    if (inited_) {
        return;
    }

    WaitForEventLoop();
    esp_netif_init();

    // 创建 STA / AP netif；确保 STA 为默认 netif（SNTP/路由走 STA）
    sta_netif_ = esp_netif_create_default_wifi_sta();
    ap_netif_ = esp_netif_create_default_wifi_ap();
    if (sta_netif_) {
        esp_netif_set_default_netif(sta_netif_);
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "esp_wifi_init: %s", esp_err_to_name(err));
    }

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, WifiEventHandler, this);
    esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, WifiEventHandler, this);

    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    // 默认 STA 模式；不在初始化阶段启动 WiFi，避免误开热点
    esp_wifi_set_mode(WIFI_MODE_STA);

    inited_ = true;
    ESP_LOGI(kTag, "Network service initialized");
}

bool NetworkService::ConnectStation(const std::string& ssid, const std::string& pass,
                                    int timeout_ms) {
    Init();
    if (connected_) {
        return true;
    }

    // 若处于 AP 模式则先关闭
    if (ap_active_) {
        StopAp();
    }

    shutting_down_ = false;
    g_reconnect_count = 0;
    EventGroupHandle_t evt = GetStaEvents();
    xEventGroupClearBits(evt, STA_GOT_IP_BIT | STA_LOST_IP_BIT | STA_CONNECTED_BIT);

    esp_wifi_set_mode(WIFI_MODE_STA);

    wifi_config_t wcfg = {};
    strncpy(reinterpret_cast<char*>(wcfg.sta.ssid), ssid.c_str(), sizeof(wcfg.sta.ssid) - 1);
    strncpy(reinterpret_cast<char*>(wcfg.sta.password), pass.c_str(),
            sizeof(wcfg.sta.password) - 1);
    wcfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wcfg.sta.pmf_cfg.capable = true;
    wcfg.sta.pmf_cfg.required = false;
    esp_wifi_set_config(WIFI_IF_STA, &wcfg);

    if (!started_) {
        // 首次启动：STA_START 事件处理器会自动 esp_wifi_connect()
        esp_wifi_start();
        started_ = true;
    } else {
        // WiFi 已在运行（如退出配置模式后重连）：主动连接
        esp_wifi_connect();
    }

    connecting_ = true;
    ESP_LOGI(kTag, "Connecting to %s...", ssid.c_str());

    // 轮询等待 IP：等待位只含 IP 事件（避免 STA_CONNECTED 常置导致秒超时），
    // 关联状态用 GetBits 单独判断，仅未关联时才重连。
    int waited = 0;
    while (waited < timeout_ms) {
        EventBits_t bits = xEventGroupWaitBits(evt, STA_GOT_IP_BIT | STA_LOST_IP_BIT,
                                               pdFALSE, pdFALSE, pdMS_TO_TICKS(2000));
        if (bits & STA_GOT_IP_BIT) {
            connected_ = true;
            connecting_ = false;
            ESP_LOGI(kTag, "Connected to %s", ssid.c_str());
            // 网络栈刚就绪，稍等让默认路由/DNS 稳定，避免立即公网 TCP connect 失败
            vTaskDelay(pdMS_TO_TICKS(300));
            return true;
        }
        waited += 2000;
        // 尚未关联（无 STA_CONNECTED_BIT）才重试连接；已关联只等 DHCP 下发 IP
        if (waited < timeout_ms && !(xEventGroupGetBits(evt) & STA_CONNECTED_BIT)) {
            ESP_LOGW(kTag, "Not associated yet, retrying connect...");
            esp_wifi_connect();
        }
    }

    connecting_ = false;
    ESP_LOGW(kTag, "Failed to connect to %s after %d ms", ssid.c_str(), timeout_ms);
    return false;
}

void NetworkService::DisconnectStation() {
    if (!inited_) return;
    esp_wifi_disconnect();
    connected_ = false;
    connecting_ = false;
    xEventGroupClearBits(GetStaEvents(), STA_GOT_IP_BIT);
}

bool NetworkService::StartAp(const std::string& ssid, const std::string& pass) {
    Init();
    if (ap_active_) return true;

    // 切换阶段抑制断网自动重连
    shutting_down_ = true;
    DisconnectStation();

    if (started_) {
        esp_wifi_stop();
        started_ = false;
    }

    esp_wifi_set_mode(WIFI_MODE_APSTA);

    wifi_config_t ap_cfg = {};
    strncpy(reinterpret_cast<char*>(ap_cfg.ap.ssid), ssid.c_str(), sizeof(ap_cfg.ap.ssid) - 1);
    if (pass.length() >= 8) {
        strncpy(reinterpret_cast<char*>(ap_cfg.ap.password), pass.c_str(),
                sizeof(ap_cfg.ap.password) - 1);
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.channel = 1;
    esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);

    esp_wifi_start();
    started_ = true;
    ap_active_ = true;
    ap_ip_ = "192.168.4.1";
    shutting_down_ = false;
    ESP_LOGI(kTag, "AP started: %s", ssid.c_str());
    return true;
}

void NetworkService::StopAp() {
    if (!ap_active_) return;
    shutting_down_ = true;
    if (started_) {
        esp_wifi_stop();
        started_ = false;
    }
    ap_active_ = false;
    shutting_down_ = false;
    ESP_LOGI(kTag, "AP stopped");
}

void NetworkService::Shutdown() {
    if (!inited_) return;
    shutting_down_ = true;
    DisconnectStation();
    if (started_) {
        esp_wifi_stop();
        started_ = false;
    }
    ap_active_ = false;
    shutting_down_ = false;
    ESP_LOGI(kTag, "WiFi shutdown");
}

namespace {
// DNS 解析主机名，成功返回 true 并填充网络字节序 IP
bool ResolveHost(const char* host, uint32_t& ip) {
    struct addrinfo hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo* res = nullptr;
    const int rc = getaddrinfo(host, nullptr, &hints, &res);
    if (rc != 0 || !res || !res->ai_addr) {
        ESP_LOGW(kTag, "DNS resolve failed: %s (rc=%d)", host ? host : "?", rc);
        if (res) freeaddrinfo(res);
        return false;
    }
    ip = reinterpret_cast<struct sockaddr_in*>(res->ai_addr)->sin_addr.s_addr;
    ESP_LOGI(kTag, "Resolved %s -> %s", host, inet_ntoa(*(struct in_addr*)&ip));
    freeaddrinfo(res);
    return true;
}

// 手动 SNTP 请求（RFC 4330）：向 server_ip 发送请求并等待响应
bool NtpRequest(uint32_t server_ip, int timeout_s, time_t& out_unix) {
    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGW(kTag, "NTP socket create failed");
        return false;
    }
    struct timeval tv = { timeout_s, 0 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(123);
    addr.sin_addr.s_addr = server_ip;

    uint8_t pkt[48] = {0};
    pkt[0] = 0x1B;  // LI=0, VN=3, Mode=3(client)
    if (sendto(sock, pkt, sizeof(pkt), 0, reinterpret_cast<struct sockaddr*>(&addr),
               sizeof(addr)) < 0) {
        ESP_LOGW(kTag, "NTP sendto failed");
        close(sock);
        return false;
    }

    uint8_t reply[48] = {0};
    socklen_t slen = sizeof(addr);
    const int len = recvfrom(sock, reply, sizeof(reply), 0,
                             reinterpret_cast<struct sockaddr*>(&addr), &slen);
    close(sock);
    if (len < 48) {
        ESP_LOGW(kTag, "NTP recv failed/timeout (len=%d)", len);
        return false;
    }
    // 应答模式须为 4（server）
    if ((reply[0] & 0x07) != 4) {
        ESP_LOGW(kTag, "NTP bad reply mode 0x%02x", reply[0]);
        return false;
    }
    // Transmit timestamp（字节 40-43），自 1900 年以来的秒数
    const uint32_t sec1900 = (static_cast<uint32_t>(reply[40]) << 24) |
                             (static_cast<uint32_t>(reply[41]) << 16) |
                             (static_cast<uint32_t>(reply[42]) << 8) |
                             static_cast<uint32_t>(reply[43]);
    if (sec1900 == 0) {
        ESP_LOGW(kTag, "NTP zero transmit timestamp");
        return false;
    }
    out_unix = static_cast<time_t>(sec1900 - 2208988800ULL);  // 1900-01-01 -> 1970-01-01
    return true;
}
}  // namespace

bool NetworkService::SyncTime(RtcPcf8563* rtc, int timeout_s) {
    if (!connected_) return false;

    // 设置北京时间时区
    setenv("TZ", "CST-8", 1);
    tzset();

    // 解析 NTP 服务器（多候选 + 固定 IP 兜底，避免 DNS 导致失败）
    uint32_t server_ip = 0;
    const char* hosts[] = {"ntp.aliyun.com", "cn.pool.ntp.org"};
    for (const char* h : hosts) {
        if (ResolveHost(h, server_ip)) {
            break;
        }
    }
    if (server_ip == 0) {
        server_ip = inet_addr("203.107.6.88");  // 阿里云 NTP 固定 IP
        ESP_LOGW(kTag, "DNS failed, using fallback IP 203.107.6.88");
    }

    time_t unix_time = 0;
    if (!NtpRequest(server_ip, timeout_s, unix_time)) {
        ESP_LOGW(kTag, "NTP request failed");
        return false;
    }

    // 写入系统时间
    struct timeval tv = { unix_time, 0 };
    settimeofday(&tv, nullptr);

    struct tm local = {};
    localtime_r(&unix_time, &local);

    ESP_LOGI(kTag, "NTP synced: %04d-%02d-%02d %02d:%02d:%02d",
             local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
             local.tm_hour, local.tm_min, local.tm_sec);

    // 写回外部 RTC（电池供电，深睡后维持计时）
    if (rtc) {
        rtc->SetTime(local);
    }
    return true;
}

}  // namespace stock
