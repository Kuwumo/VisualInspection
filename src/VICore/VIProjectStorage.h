// 作者：YJ
// 修改时间：2026-12-14

#pragma once

#include "VIProject.h"

#include <filesystem>
#include <string_view>

namespace vi::core::detail {
void validateProjectName(std::string_view name);
VIProject readProject(const std::filesystem::path& path);
void writeProject(const std::filesystem::path& path, const VIProject& project);
}
