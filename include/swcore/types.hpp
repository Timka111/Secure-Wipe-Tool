#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace swt {

enum class WipeProfile {
    SingleRandom,
    RandomAndZero,
    DoD522022M,
    MultiRandomZero
};

enum class PassKind {
    Random,
    FixedByte
};

struct WipePass {
    PassKind kind = PassKind::Random;
    std::uint8_t value = 0x00;
};

std::vector<WipePass> profilePasses(WipeProfile profile);
std::string profileLabel(WipeProfile profile);

enum class FileStatus {
    Pending,
    Wiping,
    Deleted,
    Skipped,
    Error
};

enum class LogLevel {
    Info,
    Warning,
    Error
};

struct WipeOptions {
    WipeProfile profile = WipeProfile::RandomAndZero;
    std::size_t blockSize = 1024U * 1024U;
    bool verifyFinalPass = false;
    bool dryRun = false;
    bool allowProtectedPaths = false;
};

struct TargetEntry {
    std::filesystem::path path;
    bool isDirectory = false;
    bool isSymlink = false;
    std::uint64_t sizeBytes = 0;
};

struct ScanResult {
    std::vector<TargetEntry> files;
    std::vector<std::filesystem::path> directories;
    std::vector<std::filesystem::path> blockedPaths;
    std::vector<std::string> warnings;
    std::uint64_t totalBytes = 0;
    bool hasRecursiveDirs = false;
};

struct ProgressUpdate {
    std::filesystem::path currentPath;
    std::size_t fileIndex = 0;
    std::size_t totalFiles = 0;
    std::size_t currentPass = 0;
    std::size_t totalPasses = 0;
    double fileProgress = 0.0;
    double overallProgress = 0.0;
    std::string stageText;
};

struct FileResult {
    std::filesystem::path path;
    FileStatus status = FileStatus::Pending;
    std::string message;
    std::size_t adsWipedCount = 0;
};

struct WipeSummary {
    std::size_t deletedFiles = 0;
    std::size_t deletedDirs = 0;
    std::size_t skippedItems = 0;
    std::size_t errorItems = 0;
    std::size_t adsWiped = 0;
    bool cancelled = false;
    bool dryRun = false;
};

struct WipeCallbacks {
    std::function<void(const ProgressUpdate&)> onProgress;
    std::function<void(const FileResult&)> onFileStatus;
    std::function<void(LogLevel, const std::string&)> onLog;
};

std::string pathToUtf8(const std::filesystem::path& path);

} // namespace swt
