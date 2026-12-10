#pragma once

#include "swcore/path_guard.hpp"
#include "swcore/types.hpp"

#include <filesystem>
#include <stop_token>
#include <vector>

namespace swt {

class WipeEngine {
public:
    WipeEngine() = default;

    [[nodiscard]] ScanResult scanTargets(
        const std::vector<std::filesystem::path>& roots,
        const WipeOptions& options
    ) const;

    [[nodiscard]] WipeSummary execute(
        const ScanResult& plan,
        const WipeOptions& options,
        const std::stop_token& stopToken,
        const WipeCallbacks& callbacks = {}
    ) const;

    [[nodiscard]] const PathGuard& pathGuard() const noexcept { return guard_; }

private:
    PathGuard guard_;
};

} // namespace swt
