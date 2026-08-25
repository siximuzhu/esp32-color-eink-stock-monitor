#include "stock_data.h"

#include <esp_log.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "gbk_tables.h"

namespace stock {

static const char* kTag = "StockData";

// GBK（ASCII + GB2312 双字节汉字）转 UTF-8；不可识别字节替换为 '?'
std::string GbkToUtf8(const std::string& gbk) {
    std::string out;
    out.reserve(gbk.size() + 8);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(gbk.data());
    const size_t n = gbk.size();
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = p[i];
        if (b < 0x80) {          // ASCII 直通
            out += static_cast<char>(b);
            continue;
        }
        if (i + 1 >= n) {        // 尾部残缺双字节
            out += '?';
            break;
        }
        const uint8_t hb = p[i];
        const uint8_t lb = p[i + 1];
        if (hb >= 0xB0 && hb <= 0xF7 && lb >= 0xA1 && lb <= 0xFE) {
            const uint8_t* u = s_gbk_utf8[hb - 0xB0][lb - 0xA1];
            if (u[0] != 0) {
                out.append(reinterpret_cast<const char*>(u), 3);
                ++i;             // 已消费双字节
                continue;
            }
        }
        out += '?';
    }
    return out;
}

namespace {
// 腾讯行情接口（纯 HTTP，避免 TLS 握手开销，利于低功耗）
constexpr int kMaxResponseLen = 8192;

// 响应收集器（内存不足时自动扩容）
struct RespCollector {
    char* data = nullptr;
    int len = 0;
    int cap = 0;
    bool overflow = false;

    void Append(const char* chunk, int chunk_len) {
        if (overflow || !chunk || chunk_len <= 0) return;
        if (len + chunk_len + 1 > cap) {
            int new_cap = (cap == 0) ? 1024 : cap * 2;
            if (new_cap < len + chunk_len + 1) new_cap = len + chunk_len + 1;
            if (new_cap > kMaxResponseLen * 4) {
                overflow = true;
                return;
            }
            char* nd = static_cast<char*>(realloc(data, new_cap));
            if (!nd) {
                overflow = true;
                return;
            }
            data = nd;
            cap = new_cap;
        }
        memcpy(data + len, chunk, chunk_len);
        len += chunk_len;
        data[len] = '\0';
    }
};
}  // namespace

bool StockDataFetcher::ParseLine(const std::string& line, const std::string& expect_code,
                                 StockQuote& quote) {
    // 失败诊断（节流：只打印前 5 次，避免每 10s 刷屏）
    static int s_fail_log = 0;
    auto dbg = [&](const char* why, int extra) {
        if (s_fail_log < 5) {
            ++s_fail_log;
            ESP_LOGW(kTag, "Parse fail code=%s why=%s extra=%d line='%.60s'",
                     expect_code.c_str(), why, extra, line.c_str());
        }
    };

    // 形如: v_sz000063="51~中兴通讯~000063~27.50~...";
    const size_t eq = line.find('=');
    if (eq == std::string::npos) { dbg("no_eq", 0); return false; }
    const size_t q1 = line.find('"', eq);
    if (q1 == std::string::npos) { dbg("no_quote", 0); return false; }
    const size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos) { dbg("no_q2", 0); return false; }

    // 校验代码段
    std::string token = line.substr(0, eq);
    if (!expect_code.empty()) {
        const size_t p = token.rfind(expect_code);
        if (p == std::string::npos || p + expect_code.size() != token.size()) {
            dbg("code_mismatch", static_cast<int>(token.size()));
            return false;
        }
    }

    const std::string body = line.substr(q1 + 1, q2 - q1 - 1);
    std::vector<std::string> fields;
    size_t start = 0;
    while (true) {
        size_t pos = body.find('~', start);
        if (pos == std::string::npos) {
            fields.push_back(body.substr(start));
            break;
        }
        fields.push_back(body.substr(start, pos - start));
        start = pos + 1;
    }

    // 字段：1=名称(GBK), 3=当前价, 4=昨收, 31=涨跌额, 32=涨跌幅
    if (fields.size() < 33) {
        dbg("few_fields", static_cast<int>(fields.size()));
        return false;
    }
    quote.name_gbk = fields[1];  // 保留接口 GBK 名称，供名称为空时自动补全
    quote.price = static_cast<float>(atof(fields[3].c_str()));
    quote.prev_close = static_cast<float>(atof(fields[4].c_str()));
    quote.change = static_cast<float>(atof(fields[31].c_str()));
    quote.change_pct = static_cast<float>(atof(fields[32].c_str()));

    // 兜底：用昨收计算涨跌幅
    if (quote.prev_close > 0.0f && quote.change_pct == 0.0f && quote.price != quote.prev_close) {
        quote.change = quote.price - quote.prev_close;
        quote.change_pct = quote.change / quote.prev_close * 100.0f;
    }

    quote.valid = quote.price > 0.0f;
    if (!quote.valid) {
        dbg("zero_price", 0);
    }
    return quote.valid;
}

bool StockDataFetcher::Fetch(const TerminalConfig& cfg, std::vector<StockQuote>& out_quotes) {
    out_quotes.clear();
    if (cfg.stock_count <= 0) return false;

    RespCollector rc;
    rc.cap = 2048;
    rc.data = static_cast<char*>(malloc(rc.cap));
    if (!rc.data) return false;
    rc.data[0] = '\0';

    // ============ 裸 socket 获取行情（绕开 esp_http_client 传输层截断问题） ============
    const char* host = "qt.gtimg.cn";
    const int port = 80;
    std::string path = "/q=";
    for (int i = 0; i < cfg.stock_count; ++i) {
        if (i > 0) path += ",";
        path += cfg.stocks[i].code;
    }

    // 1) DNS 解析
    struct addrinfo hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) {
        ESP_LOGW(kTag, "DNS resolve failed for %s", host);
        free(rc.data);
        return false;
    }
    struct sockaddr_in server_addr = {};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    bool resolved = false;
    char ip_str[INET_ADDRSTRLEN] = "?";
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next) {
        if (ai->ai_family == AF_INET) {
            struct sockaddr_in* sa = reinterpret_cast<struct sockaddr_in*>(ai->ai_addr);
            server_addr.sin_addr = sa->sin_addr;
            inet_ntop(AF_INET, &sa->sin_addr, ip_str, sizeof(ip_str));
            resolved = true;
            break;
        }
    }
    freeaddrinfo(res);
    if (!resolved) {
        ESP_LOGW(kTag, "No IPv4 address for %s", host);
        free(rc.data);
        return false;
    }
    ESP_LOGI(kTag, "Resolved %s -> %s", host, ip_str);

    // 2) 建立 TCP 连接（带超时）
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        ESP_LOGW(kTag, "socket() failed");
        free(rc.data);
        return false;
    }
    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);
    int conn = connect(sock, reinterpret_cast<struct sockaddr*>(&server_addr), sizeof(server_addr));
    if (conn != 0 && errno != EINPROGRESS) {
        ESP_LOGW(kTag, "connect() failed errno=%d", errno);
        close(sock);
        free(rc.data);
        return false;
    }
    if (conn != 0) {
        struct timeval tv = {5, 0};
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        if (select(sock + 1, nullptr, &wfds, nullptr, &tv) <= 0) {
            ESP_LOGW(kTag, "connect() timeout");
            close(sock);
            free(rc.data);
            return false;
        }
        int so_err = 0;
        socklen_t slen = sizeof(so_err);
        getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &slen);
        if (so_err != 0) {
            ESP_LOGW(kTag, "connect() SO_ERROR=%d", so_err);
            close(sock);
            free(rc.data);
            return false;
        }
    }
    fcntl(sock, F_SETFL, flags);

    // 3) 发送 GET 请求（Connection: close 让服务器发完即关，recv 到 0 即结束）
    std::string req = "GET " + path + " HTTP/1.1\r\n";
    req += "Host: " + std::string(host) + "\r\n";
    req += "Connection: close\r\n";
    req += "User-Agent: Mozilla/5.0\r\n";
    req += "\r\n";
    if (send(sock, req.data(), req.size(), 0) != static_cast<int>(req.size())) {
        ESP_LOGW(kTag, "send() failed");
        close(sock);
        free(rc.data);
        return false;
    }

    // 4) 循环读取直到连接关闭
    //    注意：偶发网络抖动时最后一块数据（TCP 重传）可能延迟>3s，导致 select
    //    超时提前退出、响应被截断（最后一只股票行不完整→只显示两只）。因此：
    //    - select 超时先重试若干次再放弃
    //    - 仅当 recv 返回 0（EOF，Connection: close 后服务器关闭）才确认结束
    int total = 0;
    char buf[512];
    int idle_cnt = 0;
    while (true) {
        struct timeval tv = {3, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        int sel = select(sock + 1, &rfds, nullptr, nullptr, &tv);
        if (sel < 0) break;  // 错误
        if (sel == 0) {
            // 无数据：可能是最后一块延迟到达，多等几次（最多 ~9s）再放弃
            if (++idle_cnt >= 3) break;
            continue;
        }
        idle_cnt = 0;
        int r = recv(sock, buf, sizeof(buf), 0);
        if (r == 0) break;  // EOF（服务器已关闭连接）
        if (r < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        rc.Append(buf, r);
        total += r;
        if (rc.overflow) break;
    }
    close(sock);

    if (rc.overflow || total == 0) {
        ESP_LOGW(kTag, "Empty/overflow response (len=%d)", total);
        free(rc.data);
        return false;
    }

    // 诊断：打印响应长度与开头（便于定位解析失败原因）
    ESP_LOGI(kTag, "HTTP status/len: %.12s len=%d", rc.data, total);

    // 逐行解析，每行对应一只股票
    int ok_count = 0;
    int v_lines = 0;  // 响应中行情行数量
    std::string text(rc.data, rc.len);
    free(rc.data);

    std::vector<bool> parsed(static_cast<size_t>(cfg.stock_count), false);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (line.empty() || line[0] != 'v') continue;
        ++v_lines;

        // 找到该行对应的配置标的
        for (int i = 0; i < cfg.stock_count; ++i) {
            if (parsed[static_cast<size_t>(i)]) continue;
            StockQuote q;
            q.name = cfg.stocks[i].name;
            q.code = cfg.stocks[i].code;
            if (ParseLine(line, cfg.stocks[i].code, q)) {
                out_quotes.push_back(q);
                parsed[static_cast<size_t>(i)] = true;
                ++ok_count;
                break;
            }
        }
    }

    // 诊断：定位偶发"只显示两只"——哪只没解析成功、响应是否只有两行
    if (ok_count < cfg.stock_count) {
        for (int i = 0; i < cfg.stock_count; ++i) {
            if (!parsed[static_cast<size_t>(i)]) {
                ESP_LOGW(kTag, "Stock[%d] %s (%s) NOT parsed", i,
                         cfg.stocks[i].name.c_str(), cfg.stocks[i].code.c_str());
            }
        }
        ESP_LOGW(kTag, "Response text len=%d, v_lines=%d, first 60: '%.60s'",
                 static_cast<int>(text.size()), v_lines, text.c_str());
    }

    ESP_LOGI(kTag, "Fetched %d/%d quotes", ok_count, cfg.stock_count);
    return ok_count > 0;
}

}  // namespace stock
