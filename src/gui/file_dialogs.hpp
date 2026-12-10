#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace swt::ui {

struct DialogResult {
    std::vector<std::filesystem::path> paths;
    std::string error;
};

DialogResult openFilesDialog(void* nativeParentHandle = nullptr);
std::optional<std::filesystem::path> openDirectoryDialog(std::string* errorOut = nullptr, void* nativeParentHandle = nullptr);

} // namespace swt::ui
