#pragma once
#include "VIBase/VIVariant.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace vi::text {
struct Failure : std::runtime_error {
    int code;
    Failure(int code, const std::string& message) : std::runtime_error(message), code(code) {}
};

struct Item {
    std::string name, prefix, suffix, value, missing, trueText, falseText;
    unsigned input = 0; // zero denotes a constant
    int precision = -1;
};
struct Config {
    std::string path, separator, newline;
    bool append = true, createDirectory = true, createFile = true;
    bool explicitItems = false;
    std::vector<Item> items;
};
Config parseConfig(const std::string& text);
std::string format(const Item& item, const core::VIVariant* value);
}
