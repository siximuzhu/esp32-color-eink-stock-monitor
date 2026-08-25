#include "stock_config.h"

#include <esp_log.h>
#include <nvs.h>
#include <nvs_flash.h>

#include <cstdio>
#include <cstring>

namespace stock {

static const char* kTag = "StockConfig";
static const char* kNs = "stock_cfg";

StockConfigStore& StockConfigStore::Instance() {
    static StockConfigStore store;
    return store;
}

namespace {
const char* kKeyWifiSsid = "wifi_ssid";
const char* kKeyWifiPass = "wifi_pass";
const char* kKeyCount = "stock_cnt";
const char* kKeyTimeSynced = "time_synced";
const char* kKeyRefreshMin = "refresh_min";

bool LoadString(nvs_handle_t h, const char* key, std::string& out, const char* def = "") {
    size_t len = 0;
    if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) {
        out = def;
        return false;
    }
    // 第一次调用返回的长度包含结尾 NUL。需按含 NUL 的长度分配缓冲区，
    // 写入后再去掉尾随 NUL，避免 std::string 带 \0 或被截断为空。
    out.resize(len);
    if (nvs_get_str(h, key, out.data(), &len) != ESP_OK) {
        out = def;
        return false;
    }
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return true;
}
}  // namespace

void StockConfigStore::Init() {
    cfg_ = Load();
    inited_ = true;
}

TerminalConfig StockConfigStore::Load() {
    TerminalConfig cfg;
    nvs_handle_t h = 0;
    if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGW(kTag, "NVS namespace %s not found, using defaults", kNs);
        // 默认监控股票（上证指数在最前）
        cfg.stock_count = 4;
        cfg.stocks[0] = {"上证指数", "sh000001", 0.0f, 0.0f};
        cfg.stocks[1] = {"中兴通讯", "sz000063", 0.0f, 0.0f};
        cfg.stocks[2] = {"海光信息", "sh688041", 0.0f, 0.0f};
        cfg.stocks[3] = {"兆易创新", "sh603986", 0.0f, 0.0f};
        cfg.time_synced = false;
        return cfg;
    }

    LoadString(h, kKeyWifiSsid, cfg.wifi_ssid, kDefaultWifiSsid);
    LoadString(h, kKeyWifiPass, cfg.wifi_pass, kDefaultWifiPass);

    uint8_t time_synced = 0;
    if (nvs_get_u8(h, kKeyTimeSynced, &time_synced) == ESP_OK) {
        cfg.time_synced = time_synced != 0;
    }

    int32_t count = 0;
    if (nvs_get_i32(h, kKeyCount, &count) == ESP_OK && count > 0) {
        cfg.stock_count = count > kMaxStocks ? kMaxStocks : count;
        for (int i = 0; i < cfg.stock_count; ++i) {
            char key[24];
            snprintf(key, sizeof(key), "s%d_name", i);
            LoadString(h, key, cfg.stocks[i].name, "");
            snprintf(key, sizeof(key), "s%d_code", i);
            LoadString(h, key, cfg.stocks[i].code, "");

            int32_t up = 0, down = 0;
            snprintf(key, sizeof(key), "s%d_up", i);
            if (nvs_get_i32(h, key, &up) == ESP_OK) {
                cfg.stocks[i].up_alert = static_cast<float>(up) / 100.0f;
            }
            snprintf(key, sizeof(key), "s%d_down", i);
            if (nvs_get_i32(h, key, &down) == ESP_OK) {
                cfg.stocks[i].down_alert = static_cast<float>(down) / 100.0f;
            }
        }
    } else {
        // 无配置时使用默认标的（上证指数在最前）
        cfg.stock_count = 4;
        cfg.stocks[0] = {"上证指数", "sh000001", 0.0f, 0.0f};
        cfg.stocks[1] = {"中兴通讯", "sz000063", 0.0f, 0.0f};
        cfg.stocks[2] = {"海光信息", "sh688041", 0.0f, 0.0f};
        cfg.stocks[3] = {"兆易创新", "sh603986", 0.0f, 0.0f};
    }

    // 刷新间隔（分钟），默认 5
    int32_t refresh_min = 0;
    if (nvs_get_i32(h, kKeyRefreshMin, &refresh_min) == ESP_OK && refresh_min >= 1) {
        cfg.refresh_interval_min = refresh_min > 60 ? 60 : refresh_min;
    }

    nvs_close(h);
    ESP_LOGI(kTag, "Loaded config: %d stocks, ssid=%s", cfg.stock_count, cfg.wifi_ssid.c_str());
    for (int i = 0; i < cfg.stock_count; ++i) {
        ESP_LOGI(kTag, "  stock[%d] '%s' code=%s up=%.2f down=%.2f", i,
                 cfg.stocks[i].name.c_str(), cfg.stocks[i].code.c_str(),
                 static_cast<double>(cfg.stocks[i].up_alert),
                 static_cast<double>(cfg.stocks[i].down_alert));
    }
    return cfg;
}

void StockConfigStore::Save(const TerminalConfig& cfg) {
    nvs_handle_t h = 0;
    if (nvs_open(kNs, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(kTag, "Failed to open NVS for write");
        return;
    }
    nvs_set_str(h, kKeyWifiSsid, cfg.wifi_ssid.c_str());
    nvs_set_str(h, kKeyWifiPass, cfg.wifi_pass.c_str());
    nvs_set_i32(h, kKeyCount, cfg.stock_count);
    nvs_set_u8(h, kKeyTimeSynced, cfg.time_synced ? 1 : 0);
    nvs_set_i32(h, kKeyRefreshMin, cfg.refresh_interval_min);

    for (int i = 0; i < kMaxStocks; ++i) {
        char key[24];
        if (i < cfg.stock_count) {
            snprintf(key, sizeof(key), "s%d_name", i);
            nvs_set_str(h, key, cfg.stocks[i].name.c_str());
            snprintf(key, sizeof(key), "s%d_code", i);
            nvs_set_str(h, key, cfg.stocks[i].code.c_str());
            snprintf(key, sizeof(key), "s%d_up", i);
            nvs_set_i32(h, key, static_cast<int32_t>(cfg.stocks[i].up_alert * 100.0f));
            snprintf(key, sizeof(key), "s%d_down", i);
            nvs_set_i32(h, key, static_cast<int32_t>(cfg.stocks[i].down_alert * 100.0f));
        } else {
            snprintf(key, sizeof(key), "s%d_name", i);
            nvs_erase_key(h, key);
            snprintf(key, sizeof(key), "s%d_code", i);
            nvs_erase_key(h, key);
            snprintf(key, sizeof(key), "s%d_up", i);
            nvs_erase_key(h, key);
            snprintf(key, sizeof(key), "s%d_down", i);
            nvs_erase_key(h, key);
        }
    }
    nvs_commit(h);
    nvs_close(h);

    cfg_ = cfg;
    ESP_LOGI(kTag, "Config saved: %d stocks", cfg.stock_count);
}

void StockConfigStore::MarkTimeSynced(bool synced) {
    cfg_.time_synced = synced;
    Save(cfg_);
}

}  // namespace stock
