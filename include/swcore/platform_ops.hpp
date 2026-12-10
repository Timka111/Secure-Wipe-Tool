#pragma once

#include "swcore/secure_buffer.hpp"
#include "swcore/types.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace swt {

struct StreamProgress {
    std::uint64_t bytesProcessed = 0;
    std::uint64_t totalBytes = 0;
    std::size_t passIndex = 0;
    std::size_t totalPasses = 0;
    bool verifying = false;
};

struct FileWipeOutcome {
    FileStatus status = FileStatus::Error;
    std::string message;
    std::size_t adsWiped = 0;
};

struct PlatformHooks {
    std::function<void(const StreamProgress&)> onProgress;
    std::function<void(LogLevel, const std::string&)> onLog;
};

FileWipeOutcome wipeRegularFile(
    const std::filesystem::path& path,
    const WipeOptions& options,
    const std::vector<WipePass>& passes,
    SecureBuffer& ioBuffer,
    const std::stop_token& stopToken,
    const PlatformHooks& hooks
);

bool removeEmptyDirectorySecure(
    const std::filesystem::path& dirPath,
    bool dryRun,
    std::string& errorOut
);

} // namespace swt
