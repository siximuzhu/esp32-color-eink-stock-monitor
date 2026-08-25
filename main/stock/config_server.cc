#include "config_server.h"

#include <esp_log.h>
#include <esp_timer.h>
#include <esp_http_server.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "stock_config.h"

namespace stock {

static const char* kTag = "StockConfigServer";

// 10 分钟无配置操作自动关闭热点
constexpr int64_t kConfigIdleTimeoutMs = 10LL * 60 * 1000;
// 配置界面刷新最小间隔 10 秒（JS 中实现）

namespace {
std::atomic<int64_t> g_last_activity_ms{0};

// 简易 URL 解码（'%XX' -> 字符）
std::string UrlDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            unsigned int v = 0;
            if (sscanf(in.substr(i + 1, 2).c_str(), "%02x", &v) == 1) {
                out.push_back(static_cast<char>(v));
                i += 2;
            } else {
                out.push_back(in[i]);
            }
        } else if (in[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

std::string HtmlEscape(const std::string& in) {
    std::string out;
    for (char c : in) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

std::string FloatToStr(float v) {
    char buf[16];
    if (v <= 0.0f) return "";
    snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(v));
    return buf;
}

float StrToFloat(const std::string& s) {
    if (s.empty()) return 0.0f;
    return static_cast<float>(atof(s.c_str()));
}

const char* kPageHead =
    "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
    "<title>股票行情终端配置</title>"
    "<style>"
    "body{font-family:-apple-system,'Microsoft YaHei',sans-serif;margin:0;background:#f2f3f5;color:#222}"
    ".wrap{max-width:520px;margin:0 auto;padding:16px}"
    "h1{font-size:20px;margin:8px 0 12px}"
    ".card{background:#fff;border-radius:10px;padding:14px;margin-bottom:14px;box-shadow:0 1px 4px rgba(0,0,0,.08)}"
    ".row{display:flex;gap:6px;align-items:center;margin-bottom:8px;flex-wrap:wrap}"
    "label{font-size:12px;color:#666;display:block;margin-bottom:2px}"
    "input{width:100%;box-sizing:border-box;padding:7px 8px;border:1px solid #ccc;border-radius:6px;font-size:14px}"
    ".field{flex:1;min-width:80px}"
    ".name{flex:1.4}.code{flex:1.2}.num{flex:1}"
    "button{background:#1677ff;color:#fff;border:none;border-radius:6px;padding:9px 14px;font-size:14px;cursor:pointer}"
    "button.ghost{background:#fff;color:#1677ff;border:1px solid #1677ff}"
    "button.del{background:#fff;color:#e33;border:1px solid #e33;padding:6px 8px;font-size:12px}"
    ".tip{font-size:12px;color:#999;margin-top:10px}"
    ".ok{color:#16a34a;font-weight:bold;text-align:center;padding:20px 0;font-size:16px}"
    "</style></head><body><div class=\"wrap\">";
const char* kPageTail =
    "<div class=\"tip\">配置说明：上涨预警价 / 下跌预警价留空表示不启用对应方向告警；"
    "最多 " /* kMaxStocks */ " 只股票。配置界面刷新最小间隔 10 秒（本页不做自动刷新，"
    "保存后设备将关闭热点并恢复行情监测）。</div>"
    "</div>"
    "<script>"
    "function addRow(){const t=document.getElementById('rows');const n=t.children.length;"
    "const d=document.createElement('div');d.className='row';d.innerHTML="
    "'<div class=\"field name\"><label>名称</label><input name=\"name'+n+'\" placeholder=\"股票名称\"></div>' +"
    "'<div class=\"field code\"><label>代码</label><input name=\"code'+n+'\" placeholder=\"如 sz000063\"></div>' +"
    "'<div class=\"field num\"><label>上涨预警价</label><input name=\"up'+n+'\" type=\"number\" step=\"0.01\" placeholder=\"留空不启用\"></div>' +"
    "'<div class=\"field num\"><label>下跌预警价</label><input name=\"down'+n+'\" type=\"number\" step=\"0.01\" placeholder=\"留空不启用\"></div>' +"
    "'<button class=\"del\" type=\"button\" onclick=\"this.parentElement.remove()\">删除</button>';"
    "t.appendChild(d);document.getElementById('cnt').value=t.children.length;} "
    "function submit(){const form=document.getElementById('f');document.getElementById('cnt').value=document.getElementById('rows').children.length;form.submit();}"
    "</script></body></html>";
}  // namespace

std::string BuildPage(const TerminalConfig& cfg) {
    std::string html = kPageHead;
    html += "<h1>📈 股票行情终端配置</h1>";
    html += "<form id=\"f\" method=\"post\" action=\"/save\"><div class=\"card\"><div id=\"rows\">";
    for (int i = 0; i < cfg.stock_count && i < kMaxStocks; ++i) {
        char idx[8];
        snprintf(idx, sizeof(idx), "%d", i);
        html += "<div class=\"row\">";
        html += "<div class=\"field name\"><label>名称</label><input name=\"name" + std::string(idx) + "\" value=\"" +
                HtmlEscape(cfg.stocks[i].name) + "\" placeholder=\"股票名称\"></div>";
        html += "<div class=\"field code\"><label>代码</label><input name=\"code" + std::string(idx) + "\" value=\"" +
                HtmlEscape(cfg.stocks[i].code) + "\" placeholder=\"如 sz000063\"></div>";
        html += "<div class=\"field num\"><label>上涨预警价</label><input name=\"up" + std::string(idx) +
                "\" type=\"number\" step=\"0.01\" value=\"" + FloatToStr(cfg.stocks[i].up_alert) +
                "\" placeholder=\"留空不启用\"></div>";
        html += "<div class=\"field num\"><label>下跌预警价</label><input name=\"down" + std::string(idx) +
                "\" type=\"number\" step=\"0.01\" value=\"" + FloatToStr(cfg.stocks[i].down_alert) +
                "\" placeholder=\"留空不启用\"></div>";
        html += "<button class=\"del\" type=\"button\" onclick=\"this.parentElement.remove()\">删除</button>";
        html += "</div>";
    }
    html += "</div><input type=\"hidden\" id=\"cnt\" name=\"cnt\" value=\"" + std::to_string(cfg.stock_count) + "\">";
    // WiFi 配置
    html += "<div class=\"card\"><div class=\"row\"><div class=\"field\" style=\"flex:1.3\">"
            "<label>WiFi 名称</label>"
            "<input name=\"wifi_ssid\" value=\"" + HtmlEscape(cfg.wifi_ssid) + "\" placeholder=\"路由器名\"></div>"
            "<div class=\"field\" style=\"flex:1.3\">"
            "<label>WiFi 密码</label>"
            "<input name=\"wifi_pass\" value=\"" + HtmlEscape(cfg.wifi_pass) + "\" placeholder=\"WiFi 密码\"></div></div></div>";
    html += "<div class=\"card\"><div class=\"row\"><div class=\"field\">"
            "<label>行情刷新间隔（分钟）</label>"
            "<input name=\"refresh_min\" type=\"number\" min=\"1\" max=\"60\" value=\"" +
            std::to_string(cfg.refresh_interval_min) + "\"></div></div></div>";
    html += "<div style=\"margin-top:10px;display:flex;gap:8px\">"
            "<button type=\"button\" class=\"ghost\" onclick=\"addRow()\">＋ 添加股票</button>"
            "<button type=\"button\" onclick=\"submit()\">💾 保存配置</button></div>";
    html += "</div></form>";
    html += kPageTail;
    return html;
}

esp_err_t ConfigServer::HandleGetRoot(httpd_req_t* req) {
    MarkActivity();
    TerminalConfig cfg = StockConfigStore::Instance().Get();
    std::string page = BuildPage(cfg);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, page.c_str(), page.size());
    return ESP_OK;
}

esp_err_t ConfigServer::HandlePostSave(httpd_req_t* req) {
    MarkActivity();

    char buf[512];
    int received = 0;
    std::string body;
    while ((received = httpd_req_recv(req, buf, sizeof(buf) - 1)) > 0) {
        buf[received] = '\0';
        body += buf;
        if (body.size() > 4096) {
            break;
        }
    }

    // 解析 URL 编码表单
    TerminalConfig cfg = StockConfigStore::Instance().Get();

    // 按 & 拆分
    std::vector<std::pair<std::string, std::string>> params;
    size_t start = 0;
    while (true) {
        size_t amp = body.find('&', start);
        std::string kv = (amp == std::string::npos) ? body.substr(start) : body.substr(start, amp - start);
        size_t eq = kv.find('=');
        if (eq != std::string::npos) {
            params.emplace_back(UrlDecode(kv.substr(0, eq)), UrlDecode(kv.substr(eq + 1)));
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }

    auto get = [&params](const std::string& key) -> std::string {
        for (const auto& p : params) {
            if (p.first == key) return p.second;
        }
        return "";
    };

    int count = atoi(get("cnt").c_str());
    if (count < 0) count = 0;
    if (count > kMaxStocks) count = kMaxStocks;

    cfg.stock_count = count;
    for (int i = 0; i < count; ++i) {
        std::string idx = std::to_string(i);
        cfg.stocks[i].name = get("name" + idx);
        cfg.stocks[i].code = get("code" + idx);
        cfg.stocks[i].up_alert = StrToFloat(get("up" + idx));
        cfg.stocks[i].down_alert = StrToFloat(get("down" + idx));
    }

    // 刷新间隔（分钟），1~60
    int rm = atoi(get("refresh_min").c_str());
    if (rm >= 1 && rm <= 60) {
        cfg.refresh_interval_min = rm;
    }

    // WiFi 配置（名称为空则保留原值，避免误清空导致无法联网）
    std::string wifi_ssid = get("wifi_ssid");
    std::string wifi_pass = get("wifi_pass");
    if (!wifi_ssid.empty()) {
        cfg.wifi_ssid = wifi_ssid;
        cfg.wifi_pass = wifi_pass;
    }

    // 过滤空行
    int kept = 0;
    for (int i = 0; i < count; ++i) {
        if (cfg.stocks[i].name.empty() && cfg.stocks[i].code.empty()) continue;
        cfg.stocks[kept++] = cfg.stocks[i];
    }
    cfg.stock_count = kept;

    StockConfigStore::Instance().Save(cfg);
    ESP_LOGI(kTag, "Config saved: %d stocks", cfg.stock_count);

    // 保存成功页面
    std::string page = kPageHead;
    page += "<div class=\"card\"><div class=\"ok\">✓ 配置已保存</div>";
    page += "<div style=\"text-align:center\">设备将关闭热点并恢复行情监测...</div></div>";
    page += kPageTail;
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, page.c_str(), page.size());

    // 通知主逻辑：配置完成，关闭热点重连 WiFi
    auto& server = ConfigServer::Instance();
    if (server.on_config_saved_) {
        server.on_config_saved_();
    }
    return ESP_OK;
}

void ConfigServer::MarkActivity() {
    g_last_activity_ms.store(esp_timer_get_time() / 1000, std::memory_order_relaxed);
}

ConfigServer::~ConfigServer() {
    Stop();
}

bool ConfigServer::Start() {
    if (server_) {
        return true;
    }
    MarkActivity();
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 8;
    cfg.lru_purge_enable = true;
    if (httpd_start(&server_, &cfg) != ESP_OK) {
        ESP_LOGE(kTag, "HTTP server start failed");
        server_ = nullptr;
        return false;
    }
    httpd_uri_t uri_root = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = HandleGetRoot,
        .user_ctx = nullptr,
    };
    httpd_uri_t uri_save = {
        .uri = "/save",
        .method = HTTP_POST,
        .handler = HandlePostSave,
        .user_ctx = nullptr,
    };
    httpd_register_uri_handler(server_, &uri_root);
    httpd_register_uri_handler(server_, &uri_save);
    ESP_LOGI(kTag, "Config server started");
    return true;
}

void ConfigServer::Stop() {
    if (server_) {
        httpd_stop(server_);
        server_ = nullptr;
    }
}

bool ConfigServer::IsIdleTimeout() const {
    int64_t now = esp_timer_get_time() / 1000;
    int64_t last = g_last_activity_ms.load(std::memory_order_relaxed);
    return (now - last) >= kConfigIdleTimeoutMs;
}

int64_t ConfigServer::LastActivityMs() const {
    return g_last_activity_ms.load(std::memory_order_relaxed);
}

}  // namespace stock
