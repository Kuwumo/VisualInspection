#pragma once

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace vi::json {
using Json = nlohmann::json;

// Both wire requests and toolbox slots reject ambiguous keys and non-JSON framing.
inline Json parse(std::string_view input) {
    if (input.substr(0, 3) == "\xef\xbb\xbf" || input.find('\0') != input.npos)
        throw std::invalid_argument("Unexpected BOM or NUL");
    using Event = Json::parse_event_t;
    std::vector<std::unordered_set<std::string>> objects;
    return Json::parse(input, [&](int depth, Event event, Json& value) {
        if ((event == Event::object_start || event == Event::array_start) && depth >= 128)
            throw std::invalid_argument("JSON nesting limit exceeded");
        if (event == Event::object_start) objects.emplace_back();
        if (event == Event::object_end) objects.pop_back();
        if (event == Event::key && !objects.back().insert(value.get_ref<const std::string&>()).second)
            throw std::invalid_argument("Duplicate JSON key");
        return true;
    });
}
}
