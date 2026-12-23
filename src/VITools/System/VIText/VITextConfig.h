#pragma once
#include "VIBase/VIVariant.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace vi::text {
// 节点内部用异常同时传递错误码和诊断信息，运行阶段由 publish 写入对应输出槽。
struct Failure : std::runtime_error {
    int code;
    Failure(int code, const std::string& message) : std::runtime_error(message), code(code) {}
};

// 一个启用的输出项对应一个字段。name 用于报错，真正写入的是前缀、格式化内容和后缀。
struct Item {
    // value 在常量项中保存原文，在变量项中保存缺失时的替代文本。
    // 布尔值单独使用 trueText 和 falseText。
    std::string name, prefix, suffix, value, missing, trueText, falseText;
    unsigned input = 0; // 0 表示常量项
    // -1 使用浮点数默认表示，0～17 表示定点格式的小数位数。整数不接受精度设置。
    int precision = -1;
};
struct Config {
    // newline 已转换为实际换行字节，空串表示不补行尾。
    // separator 只插入相邻字段之间。
    std::string path, separator, newline;
    bool append = true, createDirectory = true, createFile = true;
    // 记录原始列表是否非空。即使所有项都被禁用，也不能自动改为输出全部输入。
    bool explicitItems = false;
    std::vector<Item> items;
};
Config parseConfig(const std::string& text);
// 只生成字段内容。常量允许传空指针，变量缺失时按该项的 missing 策略处理。
std::string format(const Item& item, const core::VIVariant* value);
}
