#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace swt {

struct PathCheckResult {
    bool allowed = true;
    std::string reason;
};

class PathGuard {
public:
    PathGuard();

    [[nodiscard]] PathCheckResult check(const std::filesystem::path& target) const;

private:
    std::vector<std::filesystem::path> protectedExact_;
    std::vector<std::filesystem::path> protectedSubtrees_;
};

} // namespace swt
