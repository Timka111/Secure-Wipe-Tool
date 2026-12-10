#include "swcore/wipe_engine.hpp"
#include "swcore/platform_ops.hpp"
#include "swcore/secure_buffer.hpp"

#include <algorithm>
#include <set>
#include <string>

namespace swt {

namespace {

constexpr std::size_t kMinBlockSize = 4U * 1024U;
constexpr std::size_t kMaxBlockSize = 64U * 1024U * 1024U;

std::size_t clampBlockSize(std::size_t requested) noexcept {
    return std::clamp(requested, kMinBlockSize, kMaxBlockSize);
}

std::size_t pathDepth(const std::filesystem::path& p) {
    std::size_t depth = 0;
    for (const auto& _ : p) {
        (void)_;
        ++depth;
    }
    return depth;
}

std::filesystem::path normalizeForDedup(const std::filesystem::path& p) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(p, ec);
    if (ec) {
        abs = p;
    }
    return abs.lexically_normal();
}

} // namespace

std::vector<WipePass> profilePasses(WipeProfile profile) {
    switch (profile) {
    case WipeProfile::SingleRandom:
        return {
            {PassKind::Random, 0x00}
        };
    case WipeProfile::RandomAndZero:
        return {
            {PassKind::Random, 0x00},
            {PassKind::FixedByte, 0x00}
        };
    case WipeProfile::DoD522022M:
        return {
            {PassKind::FixedByte, 0x00},
            {PassKind::FixedByte, 0xFF},
            {PassKind::Random, 0x00}
        };
    case WipeProfile::MultiRandomZero:
        return {
            {PassKind::Random, 0x00},
            {PassKind::Random, 0x00},
            {PassKind::Random, 0x00},
            {PassKind::FixedByte, 0x00}
        };
    }
    return {{PassKind::Random, 0x00}};
}

std::string profileLabel(WipeProfile profile) {
    switch (profile) {
    case WipeProfile::SingleRandom:
        return "1 проход (случайные байты)";
    case WipeProfile::RandomAndZero:
        return "2 прохода (случайные байты + обнуление)";
    case WipeProfile::DoD522022M:
        return "3 прохода (0x00, 0xFF, случайные байты)";
    case WipeProfile::MultiRandomZero:
        return "4 прохода (3× случайные байты + обнуление)";
    }
    return "Неизвестный профиль";
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

ScanResult WipeEngine::scanTargets(
    const std::vector<std::filesystem::path>& roots,
    const WipeOptions& options
) const {
    ScanResult result;
    std::set<std::filesystem::path::string_type> seenFiles;
    std::set<std::filesystem::path::string_type> seenDirs;

    for (const auto& rawRoot : roots) {
        const auto root = normalizeForDedup(rawRoot);
        if (!options.allowProtectedPaths) {
            const auto check = guard_.check(root);
            if (!check.allowed) {
                result.blockedPaths.push_back(root);
                result.warnings.push_back("Заблокирован защищённый путь: " + pathToUtf8(root) + " (" + check.reason + ")");
                continue;
            }
        }

        std::error_code ec;
        const auto st = std::filesystem::symlink_status(root, ec);
        if (ec || !std::filesystem::exists(st)) {
            result.warnings.push_back("Путь не найден или недоступен: " + pathToUtf8(root));
            continue;
        }

        if (std::filesystem::is_symlink(st)) {
            if (seenFiles.insert(root.native()).second) {
                result.files.push_back(TargetEntry{root, false, true, 0});
            }
            continue;
        }

        if (std::filesystem::is_regular_file(st)) {
            const auto sz = std::filesystem::file_size(root, ec);
            const std::uint64_t sizeBytes = ec ? 0U : static_cast<std::uint64_t>(sz);
            if (seenFiles.insert(root.native()).second) {
                result.files.push_back(TargetEntry{root, false, false, sizeBytes});
                result.totalBytes += sizeBytes;
            }
            continue;
        }

        if (std::filesystem::is_directory(st)) {
            result.hasRecursiveDirs = true;
            if (seenDirs.insert(root.native()).second) {
                result.directories.push_back(root);
            }

            std::error_code iterEc;
            std::filesystem::recursive_directory_iterator it(
                root,
                std::filesystem::directory_options::skip_permission_denied,
                iterEc
            );
            std::filesystem::recursive_directory_iterator end;

            while (!iterEc && it != end) {
                const auto entryPath = normalizeForDedup(it->path());
                std::error_code entryEc;
                const auto entryStatus = it->symlink_status(entryEc);

                if (entryEc) {
                    result.warnings.push_back("Нет доступа к элементу: " + pathToUtf8(entryPath));
                } else if (!options.allowProtectedPaths && !guard_.check(entryPath).allowed) {
                    result.blockedPaths.push_back(entryPath);
                    result.warnings.push_back("Пропущен защищённый путь: " + pathToUtf8(entryPath));
                    if (std::filesystem::is_directory(entryStatus)) {
                        it.disable_recursion_pending();
                    }
                } else if (std::filesystem::is_symlink(entryStatus)) {
                    if (seenFiles.insert(entryPath.native()).second) {
                        result.files.push_back(TargetEntry{entryPath, false, true, 0});
                    }
                    it.disable_recursion_pending();
                } else if (std::filesystem::is_directory(entryStatus)) {
                    if (seenDirs.insert(entryPath.native()).second) {
                        result.directories.push_back(entryPath);
                    }
                } else if (std::filesystem::is_regular_file(entryStatus)) {
                    std::error_code sizeEc;
                    const auto sz = std::filesystem::file_size(entryPath, sizeEc);
                    const std::uint64_t sizeBytes = sizeEc ? 0U : static_cast<std::uint64_t>(sz);
                    if (seenFiles.insert(entryPath.native()).second) {
                        result.files.push_back(TargetEntry{entryPath, false, false, sizeBytes});
                        result.totalBytes += sizeBytes;
                    }
                }

                it.increment(iterEc);
            }
            if (iterEc) {
                result.warnings.push_back("Ошибка обхода каталога " + pathToUtf8(root) + ": " + iterEc.message());
            }
            continue;
        }

        if (seenFiles.insert(root.native()).second) {
            result.files.push_back(TargetEntry{root, false, false, 0});
        }
    }

    std::ranges::sort(result.directories, [](const auto& a, const auto& b) {
        return pathDepth(a) > pathDepth(b);
    });

    return result;
}

WipeSummary WipeEngine::execute(
    const ScanResult& plan,
    const WipeOptions& options,
    const std::stop_token& stopToken,
    const WipeCallbacks& callbacks
) const {
    WipeSummary summary;
    summary.dryRun = options.dryRun;

    const auto emitLog = [&](LogLevel level, const std::string& msg) {
        if (callbacks.onLog) {
            callbacks.onLog(level, msg);
        }
    };
    const auto emitStatus = [&](const FileResult& res) {
        if (callbacks.onFileStatus) {
            callbacks.onFileStatus(res);
        }
    };
    const auto emitProgress = [&](const ProgressUpdate& prog) {
        if (callbacks.onProgress) {
            callbacks.onProgress(prog);
        }
    };

    for (const auto& blocked : plan.blockedPaths) {
        ++summary.skippedItems;
        emitStatus(FileResult{blocked, FileStatus::Skipped, "Защищённый системный путь заблокирован", 0});
        emitLog(LogLevel::Warning, "Заблокирован защищённый путь: " + pathToUtf8(blocked));
    }

    const auto passes = profilePasses(options.profile);
    const std::size_t totalFiles = plan.files.size();
    const std::size_t totalPasses = passes.size();
    const std::size_t blockSize = clampBlockSize(options.blockSize);

    SecureBuffer ioBuffer(blockSize);

    // Weight each file by size + a small constant so empty files still move overall progress.
    constexpr std::uint64_t kPerFileWeight = 4096U;
    std::uint64_t totalWeight = 0;
    for (const auto& f : plan.files) {
        totalWeight += f.sizeBytes + kPerFileWeight;
    }
    if (totalWeight == 0) {
        totalWeight = 1;
    }

    std::uint64_t completedWeight = 0;

    for (std::size_t idx = 0; idx < totalFiles; ++idx) {
        if (stopToken.stop_requested()) {
            summary.cancelled = true;
            emitLog(LogLevel::Warning, "Выполнение остановлено по запросу пользователя");
            break;
        }

        const auto& entry = plan.files[idx];
        const std::uint64_t fileWeight = entry.sizeBytes + kPerFileWeight;

        if (!options.allowProtectedPaths) {
            const auto check = guard_.check(entry.path);
            if (!check.allowed) {
                ++summary.skippedItems;
                emitStatus(FileResult{entry.path, FileStatus::Skipped, check.reason, 0});
                emitLog(LogLevel::Warning, pathToUtf8(entry.path) + ": " + check.reason);
                completedWeight += fileWeight;
                continue;
            }
        }

        emitStatus(FileResult{
            entry.path,
            FileStatus::Wiping,
            options.dryRun ? "Проверка (Dry-Run)" : "Перезапись данных",
            0
        });

        emitProgress(ProgressUpdate{
            entry.path,
            idx + 1U,
            totalFiles,
            1U,
            totalPasses,
            0.0,
            static_cast<double>(completedWeight) / static_cast<double>(totalWeight),
            options.dryRun ? "Dry-Run: проверка" : "Подготовка прохода"
        });

        PlatformHooks hooks;
        hooks.onLog = emitLog;
        hooks.onProgress = [&](const StreamProgress& sp) {
            const double stepsTotal = static_cast<double>(sp.totalPasses + (options.verifyFinalPass ? 1U : 0U));
            const double byteFrac = sp.totalBytes > 0
                ? static_cast<double>(sp.bytesProcessed) / static_cast<double>(sp.totalBytes)
                : 1.0;
            const double stepIdx = sp.verifying
                ? static_cast<double>(sp.totalPasses)
                : static_cast<double>(sp.passIndex);
            const double fileFrac = std::clamp((stepIdx + byteFrac) / std::max(1.0, stepsTotal), 0.0, 1.0);
            const double overallFrac = std::clamp(
                (static_cast<double>(completedWeight) + fileFrac * static_cast<double>(fileWeight)) /
                    static_cast<double>(totalWeight),
                0.0,
                1.0
            );

            std::string stage = sp.verifying
                ? "Верификация финального прохода"
                : ("Проход " + std::to_string(sp.passIndex + 1U) + " из " + std::to_string(sp.totalPasses));

            emitProgress(ProgressUpdate{
                entry.path,
                idx + 1U,
                totalFiles,
                std::min(sp.passIndex + 1U, sp.totalPasses),
                sp.totalPasses,
                fileFrac,
                overallFrac,
                stage
            });
        };

        const auto outcome = wipeRegularFile(entry.path, options, passes, ioBuffer, stopToken, hooks);
        summary.adsWiped += outcome.adsWiped;

        if (stopToken.stop_requested() && outcome.status != FileStatus::Deleted) {
            summary.cancelled = true;
            ++summary.skippedItems;
            emitStatus(FileResult{entry.path, FileStatus::Skipped, "Операция отменена", outcome.adsWiped});
            emitLog(LogLevel::Warning, "Отменено на файле: " + pathToUtf8(entry.path));
            break;
        }

        switch (outcome.status) {
        case FileStatus::Deleted:
            ++summary.deletedFiles;
            emitLog(LogLevel::Info, "Удалён: " + pathToUtf8(entry.path) + " (" + outcome.message + ")");
            break;
        case FileStatus::Skipped:
            ++summary.skippedItems;
            emitLog(options.dryRun ? LogLevel::Info : LogLevel::Warning,
                    "Пропущен: " + pathToUtf8(entry.path) + " — " + outcome.message);
            break;
        case FileStatus::Error:
            ++summary.errorItems;
            emitLog(LogLevel::Error, "Ошибка: " + pathToUtf8(entry.path) + " — " + outcome.message);
            break;
        case FileStatus::Pending:
        case FileStatus::Wiping:
            break;
        }

        emitStatus(FileResult{entry.path, outcome.status, outcome.message, outcome.adsWiped});
        completedWeight += fileWeight;

        emitProgress(ProgressUpdate{
            entry.path,
            idx + 1U,
            totalFiles,
            totalPasses,
            totalPasses,
            1.0,
            std::clamp(static_cast<double>(completedWeight) / static_cast<double>(totalWeight), 0.0, 1.0),
            outcome.message
        });
    }

    if (!summary.cancelled) {
        for (const auto& dir : plan.directories) {
            if (stopToken.stop_requested()) {
                summary.cancelled = true;
                emitLog(LogLevel::Warning, "Удаление каталогов остановлено пользователем");
                break;
            }
            if (!options.allowProtectedPaths && !guard_.check(dir).allowed) {
                ++summary.skippedItems;
                emitLog(LogLevel::Warning, "Каталог защищён и пропущен: " + pathToUtf8(dir));
                continue;
            }

            std::string dirErr;
            if (removeEmptyDirectorySecure(dir, options.dryRun, dirErr)) {
                if (options.dryRun) {
                    emitLog(LogLevel::Info, "[Dry-Run] Каталог запланирован к удалению: " + pathToUtf8(dir));
                } else {
                    ++summary.deletedDirs;
                    emitLog(LogLevel::Info, "Удалён каталог: " + pathToUtf8(dir));
                }
            } else {
                ++summary.skippedItems;
                emitLog(LogLevel::Warning, "Каталог не удалён: " + pathToUtf8(dir) + " — " + dirErr);
            }
        }
    }

    ioBuffer.wipe();
    return summary;
}

} // namespace swt
