#include "swcore/platform_ops.hpp"
#include "swcore/csprng.hpp"
#include "swcore/sha256.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace swt {

namespace {

class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}
    ~UniqueFd() noexcept { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset();
            fd_ = std::exchange(other.fd_, -1);
        }
        return *this;
    }

    void reset(int fd = -1) noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = fd;
    }

    [[nodiscard]] int get() const noexcept { return fd_; }
    [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

private:
    int fd_ = -1;
};

std::string formatErrno(int err) {
    return std::string(std::strerror(err)) + " (errno=" + std::to_string(err) + ")";
}

bool writeAll(int fd, const std::uint8_t* data, std::size_t length, int& errOut) {
    std::size_t offset = 0;
    while (offset < length) {
        const ssize_t n = ::write(fd, data + offset, length - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            errOut = errno;
            return false;
        }
        if (n == 0) {
            errOut = EIO;
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }
    return true;
}

void syncDirectory(const std::filesystem::path& dir) noexcept {
    if (dir.empty()) {
        return;
    }
    UniqueFd dirFd(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (dirFd.valid()) {
        ::fsync(dirFd.get());
    }
}

std::filesystem::path renameToRandomSibling(const std::filesystem::path& originalPath) {
    const auto parent = originalPath.parent_path();
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto candidate = parent / (generateRandomHex(12) + ".tmp");
        struct stat st{};
        if (::lstat(candidate.c_str(), &st) == 0) {
            continue;
        }
        if (::rename(originalPath.c_str(), candidate.c_str()) == 0) {
            syncDirectory(parent);
            return candidate;
        }
        if (errno != EEXIST && errno != ENOTEMPTY) {
            break;
        }
    }
    return originalPath;
}

} // namespace

FileWipeOutcome wipeRegularFile(
    const std::filesystem::path& path,
    const WipeOptions& options,
    const std::vector<WipePass>& passes,
    SecureBuffer& ioBuffer,
    const std::stop_token& stopToken,
    const PlatformHooks& hooks
) {
    FileWipeOutcome outcome;

    struct stat lst{};
    if (::lstat(path.c_str(), &lst) != 0) {
        outcome.status = FileStatus::Error;
        outcome.message = "lstat: " + formatErrno(errno);
        return outcome;
    }
    if (S_ISLNK(lst.st_mode)) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Символическая ссылка пропущена";
        return outcome;
    }
    if (!S_ISREG(lst.st_mode)) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Объект не является обычным файлом";
        return outcome;
    }

    if (options.dryRun) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Dry-Run: файл проверен без изменений";
        return outcome;
    }

    UniqueFd fd(::open(path.c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC));
    if (!fd.valid()) {
        if (errno == ELOOP) {
            outcome.status = FileStatus::Skipped;
            outcome.message = "Открытие заблокировано: обнаружена символическая ссылка (O_NOFOLLOW)";
            return outcome;
        }
        outcome.status = FileStatus::Error;
        outcome.message = "Не удалось открыть файл: " + formatErrno(errno);
        return outcome;
    }

    struct stat st{};
    if (::fstat(fd.get(), &st) != 0) {
        outcome.status = FileStatus::Error;
        outcome.message = "fstat: " + formatErrno(errno);
        return outcome;
    }
    if (!S_ISREG(st.st_mode)) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Открытие отклонено: дескриптор не указывает на обычный файл";
        return outcome;
    }
    if (st.st_dev != lst.st_dev || st.st_ino != lst.st_ino) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Файл был подменён между проверкой и открытием";
        return outcome;
    }
    if (st.st_nlink > 1 && hooks.onLog) {
        hooks.onLog(
            LogLevel::Warning,
            pathToUtf8(path) + ": файл имеет жёсткие ссылки (" + std::to_string(st.st_nlink) + ")"
        );
    }

    const auto fileSize = st.st_size > 0 ? static_cast<std::uint64_t>(st.st_size) : 0U;
    const std::size_t totalPasses = passes.size();
    Sha256 expectedHash;

    for (std::size_t passIdx = 0; passIdx < totalPasses; ++passIdx) {
        if (stopToken.stop_requested()) {
            outcome.status = FileStatus::Skipped;
            outcome.message = "Операция отменена пользователем";
            ioBuffer.wipe();
            return outcome;
        }

        if (::lseek(fd.get(), 0, SEEK_SET) < 0) {
            outcome.status = FileStatus::Error;
            outcome.message = "lseek: " + formatErrno(errno);
            ioBuffer.wipe();
            return outcome;
        }

        const WipePass& pass = passes[passIdx];
        const bool isFinalPass = (passIdx + 1U == totalPasses);
        const bool trackHash = options.verifyFinalPass && isFinalPass;
        if (trackHash) {
            expectedHash.reset();
        }
        if (pass.kind == PassKind::FixedByte) {
            std::memset(ioBuffer.data(), pass.value, ioBuffer.size());
        }

        std::uint64_t remaining = fileSize;
        std::uint64_t processed = 0;

        while (remaining > 0) {
            if (stopToken.stop_requested()) {
                outcome.status = FileStatus::Skipped;
                outcome.message = "Операция отменена пользователем";
                ioBuffer.wipe();
                return outcome;
            }

            const auto chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(remaining, static_cast<std::uint64_t>(ioBuffer.size()))
            );
            if (pass.kind == PassKind::Random) {
                std::string rngErr;
                if (!fillRandomBytes(ioBuffer.span().first(chunk), &rngErr)) {
                    outcome.status = FileStatus::Error;
                    outcome.message = "Ошибка CSPRNG: " + rngErr;
                    ioBuffer.wipe();
                    return outcome;
                }
            }

            int writeErr = 0;
            if (!writeAll(fd.get(), ioBuffer.data(), chunk, writeErr)) {
                outcome.status = FileStatus::Error;
                outcome.message = "Ошибка записи: " + formatErrno(writeErr);
                ioBuffer.wipe();
                return outcome;
            }

            if (trackHash) {
                expectedHash.update(std::span<const std::uint8_t>(ioBuffer.data(), chunk));
            }

            remaining -= static_cast<std::uint64_t>(chunk);
            processed += static_cast<std::uint64_t>(chunk);

            if (hooks.onProgress) {
                hooks.onProgress(StreamProgress{processed, fileSize, passIdx, totalPasses, false});
            }
        }

        const int syncRc = isFinalPass ? ::fsync(fd.get()) : ::fdatasync(fd.get());
        if (syncRc != 0 && errno != EINVAL && errno != EROFS) {
            outcome.status = FileStatus::Error;
            outcome.message = "Ошибка синхронизации с диском: " + formatErrno(errno);
            ioBuffer.wipe();
            return outcome;
        }
    }

    if (options.verifyFinalPass && fileSize > 0) {
        if (stopToken.stop_requested()) {
            outcome.status = FileStatus::Skipped;
            outcome.message = "Операция отменена пользователем";
            ioBuffer.wipe();
            return outcome;
        }

        const auto expectedDigest = expectedHash.finalize();
        if (::lseek(fd.get(), 0, SEEK_SET) < 0) {
            outcome.status = FileStatus::Error;
            outcome.message = "lseek (верификация): " + formatErrno(errno);
            ioBuffer.wipe();
            return outcome;
        }

        Sha256 actualHash;
        std::uint64_t remaining = fileSize;
        std::uint64_t processed = 0;

        while (remaining > 0) {
            if (stopToken.stop_requested()) {
                outcome.status = FileStatus::Skipped;
                outcome.message = "Операция отменена пользователем";
                ioBuffer.wipe();
                return outcome;
            }

            const auto chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(remaining, static_cast<std::uint64_t>(ioBuffer.size()))
            );
            const ssize_t n = ::read(fd.get(), ioBuffer.data(), chunk);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                outcome.status = FileStatus::Error;
                outcome.message = "Ошибка чтения при верификации: " + formatErrno(errno);
                ioBuffer.wipe();
                return outcome;
            }
            if (n == 0) {
                outcome.status = FileStatus::Error;
                outcome.message = "Неожиданный конец файла при верификации";
                ioBuffer.wipe();
                return outcome;
            }

            actualHash.update(std::span<const std::uint8_t>(ioBuffer.data(), static_cast<std::size_t>(n)));
            remaining -= static_cast<std::uint64_t>(n);
            processed += static_cast<std::uint64_t>(n);

            if (hooks.onProgress) {
                hooks.onProgress(StreamProgress{processed, fileSize, totalPasses, totalPasses, true});
            }
        }

        if (actualHash.finalize() != expectedDigest) {
            outcome.status = FileStatus::Error;
            outcome.message = "Верификация финального прохода не пройдена: содержимое на диске отличается";
            ioBuffer.wipe();
            return outcome;
        }
    }

    if (::ftruncate(fd.get(), 0) == 0) {
        ::fsync(fd.get());
    }
    fd.reset();
    ioBuffer.wipe();

    const auto renamed = renameToRandomSibling(path);
    if (::unlink(renamed.c_str()) != 0) {
        outcome.status = FileStatus::Error;
        outcome.message = "Файл перезаписан, но не удалён: " + formatErrno(errno);
        return outcome;
    }
    syncDirectory(path.parent_path());

    outcome.status = FileStatus::Deleted;
    outcome.message = options.verifyFinalPass ? "Перезаписан, проверен и удалён" : "Перезаписан и удалён";
    return outcome;
}

bool removeEmptyDirectorySecure(
    const std::filesystem::path& dirPath,
    bool dryRun,
    std::string& errorOut
) {
    struct stat lst{};
    if (::lstat(dirPath.c_str(), &lst) != 0) {
        errorOut = "lstat: " + formatErrno(errno);
        return false;
    }
    if (S_ISLNK(lst.st_mode)) {
        errorOut = "Символическая ссылка на каталог пропущена";
        return false;
    }
    if (dryRun) {
        return true;
    }

    const auto renamed = renameToRandomSibling(dirPath);
    if (::rmdir(renamed.c_str()) != 0) {
        errorOut = "rmdir: " + formatErrno(errno);
        return false;
    }
    syncDirectory(dirPath.parent_path());
    return true;
}

} // namespace swt
