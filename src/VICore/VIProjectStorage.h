// 作者：YJ
// 修改时间：2026-12-17

#pragma once

#include "VIProject.h"

#include <filesystem>
#include <set>
#include <string_view>

namespace vi::core::detail {
std::string newUuid();
bool validUid(const std::string& uid);
std::string utcNow();
void validateMetadataKey(std::string_view key);
void validateProjectName(std::string_view name);
VIProjectSnapshot readProject(const std::filesystem::path& path);
void writeProject(const std::filesystem::path& path, const VIProjectSnapshot& snapshot,
                  bool replaceMetadata, const std::set<std::string>& removedKeys);
}
