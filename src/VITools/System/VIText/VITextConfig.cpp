#include "VITextConfig.h"
#include "VIBase/VIJson.h"
#include <algorithm>
#include <charconv>

namespace vi::text {
namespace {
using json::Json;
// 顶层配置、常量项和变量项分别限制字段，避免拼错的配置项被静默忽略。
void fields(const Json& object, std::initializer_list<std::string_view> keys) {
    if (!object.is_object()) throw Failure(1001, "Expected object");
    for (auto it = object.begin(); it != object.end(); ++it)
        if (std::find(keys.begin(), keys.end(), it.key()) == keys.end())
            throw Failure(1001, "Unknown field: " + it.key());
}

Item parseItem(const Json& obj, std::size_t index) {
    // 未命名时保留原数组下标，便于从错误信息定位到配置中的条目。
    Item item;
    item.name = obj.value("name", "items[" + std::to_string(index) + "]");
    item.prefix = obj.value("prefix", "");
    item.suffix = obj.value("suffix", "");
    // 常量直接保存字符串，沿用 input 为 0 的标记。变量项必须显式给出数据槽号。
    const auto source = obj.at("source").get<std::string>();
    if (source == "constant") {
        fields(obj, {"name","enabled","source","value","prefix","suffix"});
        item.value = obj.at("value").get<std::string>();
        return item;
    }
    if (source != "variable") throw Failure(1001, item.name + ": invalid source");
    fields(obj, {"name","enabled","source","inputIndex","defaultValue","missingPolicy",
                 "prefix","suffix","format","trueText","falseText"});
    // 0 号输入用于文件路径。这里在转换为 unsigned 之前检查范围，防止大整数截断。
    const auto& slot = obj.at("inputIndex");
    if (!slot.is_number_unsigned() || slot == 0 || slot > 255)
        throw Failure(1009, item.name + ": expected inputIndex 1..255");
    item.input = slot.get<unsigned>();
    // 未指定策略时，有默认文本就使用它，否则缺失即报错。
    // 显式选择 default 必须提供 defaultValue。
    item.missing = obj.value("missingPolicy", obj.contains("defaultValue") ? "default" : "error");
    if (item.missing != "empty" && item.missing != "error" &&
        !(item.missing == "default" && obj.contains("defaultValue")))
        throw Failure(1001, item.name + ": invalid missingPolicy or missing defaultValue");
    item.value = obj.value("defaultValue", "");
    item.trueText = obj.value("trueText", "true");
    item.falseText = obj.value("falseText", "false");
    // 跳过 F 后解析小数位数，检查结束位置以拒绝 F2abc 这类只有前半段合法的格式。
    const auto spec = obj.value("format", "");
    if (!spec.empty()) {
        const auto end = spec.data() + spec.size();
        auto result = std::from_chars(spec.data() + 1, end, item.precision);
        if (spec.front() != 'F' || result.ec != std::errc{} || result.ptr != end ||
            item.precision < 0 || item.precision > 17)
            throw Failure(1007, item.name + ": expected F0..F17");
    }
    return item;
}
}

Config parseConfig(const std::string& text) try {
    const auto obj = json::parse(text);
    fields(obj, {"version","filePath","writeMode","encoding","autoCreateDirectory",
                 "autoCreateFile","appendNewLine","lineEnding","separator","items"});
    Config config;
    if (obj.contains("version") && (!obj.at("version").is_number_unsigned() || obj.at("version") != 1))
        throw Failure(1001, "Unsupported config version");
    // 在初始化阶段把模式和行尾名称转换为运行时配置，写入时无需再次解释 JSON。
    auto mode = obj.value("writeMode", "append");
    auto ending = obj.value("lineEnding", "CRLF");
    if ((mode != "append" && mode != "overwrite") || (ending != "LF" && ending != "CRLF") ||
        obj.value("encoding", "UTF-8") != "UTF-8")
        throw Failure(1001, "Invalid writeMode, lineEnding or encoding");
    config.append = mode == "append";
    config.path = obj.value("filePath", "Output/result.txt");
    config.createFile = obj.value("autoCreateFile", true);
    config.createDirectory = obj.value("autoCreateDirectory", true);
    config.separator = obj.value("separator", ",");
    if (obj.value("appendNewLine", true)) config.newline = ending == "LF" ? "\n" : "\r\n";
    if (obj.contains("items")) {
        const auto& list = obj.at("items");
        if (!list.is_array()) throw Failure(1001, "Expected items array");
        // 先判断原数组是否非空，再筛选启用项。省略 items 和传入空数组都采用自动枚举模式。
        config.explicitItems = !list.empty();
        for (std::size_t i = 0; i < list.size(); ++i) {
            try {
                if (list[i].value("enabled", true)) config.items.push_back(parseItem(list[i], i));
            } catch (const json::Json::exception& e) {
                throw Failure(1001, "items[" + std::to_string(i) + "]: " + e.what());
            }
        }
    }
    return config;
} catch (const json::Json::exception& e) {
    throw Failure(1001, e.what());
}
}
