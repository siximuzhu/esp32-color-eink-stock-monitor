/**
 * @file stock_data.h
 * @brief 股票行情数据获取与解析（腾讯行情接口）
 *
 * - 仅在有网络时调用；请求超时/解析失败返回 false，调用方保留原画面
 */
#ifndef STOCK_STOCK_DATA_H
#define STOCK_STOCK_DATA_H

#include <string>
#include <vector>

#include "stock_config.h"

namespace stock {

// 单只股票行情快照
struct StockQuote {
    std::string name;       // 显示名（优先用配置中的 UTF-8 名称；配置为空时用接口 GBK 名称转 UTF-8）
    std::string code;       // 行情代码，如 sz000063
    std::string name_gbk;   // 接口返回的名称（GBK 编码，需转 UTF-8 后才可显示/保存）
    float price = 0.0f;     // 当前价
    float prev_close = 0.0f;// 昨收
    float change = 0.0f;    // 涨跌额
    float change_pct = 0.0f;// 涨跌幅（%）
    bool valid = false;     // 该标的是否获取成功
};

// GBK（单字节 ASCII + GB2312 双字节汉字）转 UTF-8；不可识别字节替换为 '?'
std::string GbkToUtf8(const std::string& gbk);

class StockDataFetcher {
public:
    // 从行情接口获取配置中所有标的的报价。
    // 成功返回 true（至少一个标的成功）；失败返回 false，调用方保留原画面。
    bool Fetch(const TerminalConfig& cfg, std::vector<StockQuote>& out_quotes);

private:
    // 解析单条响应文本（形如 v_sz000063="...";），成功填充 quote
    static bool ParseLine(const std::string& line, const std::string& expect_code,
                          StockQuote& quote);
};

}  // namespace stock

#endif  // STOCK_STOCK_DATA_H
