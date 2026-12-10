#include "swcore/platform_ops.hpp"
#include "swcore/csprng.hpp"
#include "swcore/sha256.hpp"

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

namespace swt {

namespace {

class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE h) noexcept : handle_(h) {}
    ~UniqueHandle() noexcept { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept
        : handle_(std::exchange(other.handle_, INVALID_HANDLE_VALUE)) {}

    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = std::exchange(other.handle_, INVALID_HANDLE_VALUE);
        }
        return *this;
    }

    void reset(HANDLE h = INVALID_HANDLE_VALUE) noexcept {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            ::CloseHandle(handle_);
        }
        handle_ = h;
    }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

class UniqueFindStream {
public:
    UniqueFindStream() noexcept = default;
    explicit UniqueFindStream(HANDLE h) noexcept : handle_(h) {}
    ~UniqueFindStream() noexcept {
        if (handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr) {
            ::FindClose(handle_);
        }
    }

    UniqueFindStream(const UniqueFindStream&) = delete;
    UniqueFindStream& operator=(const UniqueFindStream&) = delete;

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] bool valid() const noexcept {
        return handle_ != INVALID_HANDLE_VALUE && handle_ != nullptr;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
};

std::string wideToUtf8(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    const int needed = ::WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr
    );
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr
    );
    return out;
}

std::string formatWinError(DWORD code) {
    LPWSTR raw = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = ::FormatMessageW(
        flags, nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&raw), 0, nullptr
    );

    std::string msg;
    if (len > 0 && raw != nullptr) {
        std::wstring ws(raw, len);
        while (!ws.empty() && (ws.back() == L'\r' || ws.back() == L'\n' || ws.back() == L' ')) {
            ws.pop_back();
        }
        msg = wideToUtf8(ws);
    } else {
        msg = "Win32 error";
    }
    if (raw != nullptr) {
        ::LocalFree(raw);
    }
    return msg + " (код " + std::to_string(code) + ")";
}

std::wstring toExtendedPath(const std::filesystem::path& path) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(path, ec);
    if (ec) {
        abs = path;
    }
    abs = abs.lexically_normal();

    std::wstring ws = abs.wstring();
    std::ranges::replace(ws, L'/', L'\\');
    if (ws.starts_with(L"\\\\?\\")) {
        return ws;
    }
    if (ws.starts_with(L"\\\\")) {
        return L"\\\\?\\UNC\\" + ws.substr(2);
    }
    return L"\\\\?\\" + ws;
}

bool equalsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

std::vector<std::wstring> enumerateAlternateStreams(const std::wstring& extendedPath, std::string* warnOut) {
    std::vector<std::wstring> streams;
    WIN32_FIND_STREAM_DATA data{};
    UniqueFindStream findHandle(::FindFirstStreamW(extendedPath.c_str(), FindStreamInfoStandard, &data, 0));
    if (!findHandle.valid()) {
        const DWORD err = ::GetLastError();
        if (err != ERROR_HANDLE_EOF && err != ERROR_INVALID_FUNCTION && err != ERROR_NOT_SUPPORTED && warnOut != nullptr) {
            *warnOut = "Не удалось перечислить ADS: " + formatWinError(err);
        }
        return streams;
    }

    do {
        std::wstring name(data.cStreamName);
        if (!name.empty() && !equalsIgnoreCase(name, L"::$DATA")) {
            streams.push_back(std::move(name));
        }
    } while (::FindNextStreamW(findHandle.get(), &data) != 0);

    return streams;
}

bool writeAll(HANDLE handle, const std::uint8_t* data, std::size_t length, DWORD& errOut) {
    std::size_t offset = 0;
    constexpr std::size_t kMaxChunk = static_cast<std::size_t>(std::numeric_limits<DWORD>::max());
    while (offset < length) {
        const auto chunk = static_cast<DWORD>(std::min(length - offset, kMaxChunk));
        DWORD written = 0;
        if (::WriteFile(handle, data + offset, chunk, &written, nullptr) == 0) {
            errOut = ::GetLastError();
            return false;
        }
        if (written == 0) {
            errOut = ERROR_WRITE_FAULT;
            return false;
        }
        offset += static_cast<std::size_t>(written);
    }
    return true;
}

bool overwriteOpenHandle(
    HANDLE handle,
    std::uint64_t sizeBytes,
    const std::vector<WipePass>& passes,
    bool verifyFinalPass,
    SecureBuffer& ioBuffer,
    const std::stop_token& stopToken,
    const PlatformHooks* hooks,
    std::string& errorOut,
    bool& cancelledOut
) {
    cancelledOut = false;
    const std::size_t totalPasses = passes.size();
    Sha256 expectedHash;

    for (std::size_t passIdx = 0; passIdx < totalPasses; ++passIdx) {
        if (stopToken.stop_requested()) {
            cancelledOut = true;
            return false;
        }

        LARGE_INTEGER zero{};
        if (::SetFilePointerEx(handle, zero, nullptr, FILE_BEGIN) == 0) {
            errorOut = "SetFilePointerEx: " + formatWinError(::GetLastError());
            return false;
        }

        const WipePass& pass = passes[passIdx];
        const bool trackHash = verifyFinalPass && (passIdx + 1U == totalPasses);
        if (trackHash) {
            expectedHash.reset();
        }
        if (pass.kind == PassKind::FixedByte) {
            std::memset(ioBuffer.data(), pass.value, ioBuffer.size());
        }

        std::uint64_t remaining = sizeBytes;
        std::uint64_t processed = 0;

        while (remaining > 0) {
            if (stopToken.stop_requested()) {
                cancelledOut = true;
                return false;
            }

            const auto chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(remaining, static_cast<std::uint64_t>(ioBuffer.size()))
            );
            if (pass.kind == PassKind::Random) {
                std::string rngErr;
                if (!fillRandomBytes(ioBuffer.span().first(chunk), &rngErr)) {
                    errorOut = "Ошибка CSPRNG: " + rngErr;
                    return false;
                }
            }

            DWORD writeErr = 0;
            if (!writeAll(handle, ioBuffer.data(), chunk, writeErr)) {
                errorOut = "Ошибка записи: " + formatWinError(writeErr);
                return false;
            }

            if (trackHash) {
                expectedHash.update(std::span<const std::uint8_t>(ioBuffer.data(), chunk));
            }

            remaining -= static_cast<std::uint64_t>(chunk);
            processed += static_cast<std::uint64_t>(chunk);

            if (hooks != nullptr && hooks->onProgress) {
                hooks->onProgress(StreamProgress{processed, sizeBytes, passIdx, totalPasses, false});
            }
        }

        if (::FlushFileBuffers(handle) == 0) {
            errorOut = "FlushFileBuffers: " + formatWinError(::GetLastError());
            return false;
        }
    }

    if (verifyFinalPass && sizeBytes > 0) {
        if (stopToken.stop_requested()) {
            cancelledOut = true;
            return false;
        }

        const auto expectedDigest = expectedHash.finalize();
        LARGE_INTEGER zero{};
        if (::SetFilePointerEx(handle, zero, nullptr, FILE_BEGIN) == 0) {
            errorOut = "SetFilePointerEx (верификация): " + formatWinError(::GetLastError());
            return false;
        }

        Sha256 actualHash;
        std::uint64_t remaining = sizeBytes;
        std::uint64_t processed = 0;

        while (remaining > 0) {
            if (stopToken.stop_requested()) {
                cancelledOut = true;
                return false;
            }

            const auto chunk = static_cast<DWORD>(
                std::min<std::uint64_t>(
                    remaining,
                    std::min<std::uint64_t>(ioBuffer.size(), std::numeric_limits<DWORD>::max())
                )
            );
            DWORD bytesRead = 0;
            if (::ReadFile(handle, ioBuffer.data(), chunk, &bytesRead, nullptr) == 0) {
                errorOut = "Ошибка чтения при верификации: " + formatWinError(::GetLastError());
                return false;
            }
            if (bytesRead == 0) {
                errorOut = "Неожиданный конец файла при верификации";
                return false;
            }

            actualHash.update(std::span<const std::uint8_t>(ioBuffer.data(), static_cast<std::size_t>(bytesRead)));
            remaining -= static_cast<std::uint64_t>(bytesRead);
            processed += static_cast<std::uint64_t>(bytesRead);

            if (hooks != nullptr && hooks->onProgress) {
                hooks->onProgress(StreamProgress{processed, sizeBytes, totalPasses, totalPasses, true});
            }
        }

        if (actualHash.finalize() != expectedDigest) {
            errorOut = "Верификация финального прохода не пройдена: содержимое на диске отличается";
            return false;
        }
    }

    LARGE_INTEGER zero{};
    if (::SetFilePointerEx(handle, zero, nullptr, FILE_BEGIN) != 0) {
        ::SetEndOfFile(handle);
        ::FlushFileBuffers(handle);
    }

    return true;
}

std::wstring renameToRandomSibling(const std::filesystem::path& originalPath, const std::wstring& originalExt) {
    const auto parent = originalPath.parent_path();
    for (int attempt = 0; attempt < 8; ++attempt) {
        const auto randomName = generateRandomHex(12) + ".tmp";
        const auto candidate = parent / randomName;
        const auto candidateExt = toExtendedPath(candidate);
        if (::MoveFileExW(originalExt.c_str(), candidateExt.c_str(), MOVEFILE_WRITE_THROUGH) != 0) {
            return candidateExt;
        }
        const DWORD err = ::GetLastError();
        if (err != ERROR_ALREADY_EXISTS && err != ERROR_FILE_EXISTS) {
            break;
        }
    }
    return originalExt;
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
    const std::wstring extPath = toExtendedPath(path);

    const DWORD attrs = ::GetFileAttributesW(extPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        outcome.status = FileStatus::Error;
        outcome.message = "Не удалось прочитать атрибуты файла: " + formatWinError(::GetLastError());
        return outcome;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Символическая ссылка или точка повторной обработки пропущена";
        return outcome;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Объект является каталогом";
        return outcome;
    }

    std::string adsWarn;
    const auto adsStreams = enumerateAlternateStreams(extPath, &adsWarn);
    if (!adsWarn.empty() && hooks.onLog) {
        hooks.onLog(LogLevel::Warning, pathToUtf8(path) + ": " + adsWarn);
    }

    if (options.dryRun) {
        for (const auto& streamName : adsStreams) {
            if (hooks.onLog) {
                hooks.onLog(LogLevel::Info, "[Dry-Run] Обнаружен альтернативный поток (ADS): " +
                                                pathToUtf8(path) + wideToUtf8(streamName));
            }
        }
        outcome.status = FileStatus::Skipped;
        outcome.adsWiped = adsStreams.size();
        outcome.message = "Dry-Run: файл проверен без изменений";
        if (!adsStreams.empty()) {
            outcome.message += " (ADS: " + std::to_string(adsStreams.size()) + ")";
        }
        return outcome;
    }

    if ((attrs & FILE_ATTRIBUTE_READONLY) != 0) {
        const DWORD cleared = attrs & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY);
        if (::SetFileAttributesW(extPath.c_str(), cleared == 0 ? FILE_ATTRIBUTE_NORMAL : cleared) == 0) {
            outcome.status = FileStatus::Error;
            outcome.message = "Не удалось снять атрибут Read-Only: " + formatWinError(::GetLastError());
            return outcome;
        }
    }

    // Overwrite and remove named Alternate Data Streams before locking the main stream exclusively.
    for (const auto& streamName : adsStreams) {
        if (stopToken.stop_requested()) {
            outcome.status = FileStatus::Skipped;
            outcome.message = "Операция отменена пользователем";
            ioBuffer.wipe();
            return outcome;
        }

        const std::wstring adsExtPath = extPath + streamName;
        UniqueHandle adsHandle(::CreateFileW(
            adsExtPath.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
            nullptr
        ));
        if (!adsHandle.valid()) {
            if (hooks.onLog) {
                hooks.onLog(LogLevel::Warning, "Не удалось открыть ADS " + wideToUtf8(streamName) +
                                                   ": " + formatWinError(::GetLastError()));
            }
            continue;
        }

        LARGE_INTEGER adsSize{};
        if (::GetFileSizeEx(adsHandle.get(), &adsSize) == 0) {
            adsSize.QuadPart = 0;
        }

        std::string adsErr;
        bool cancelled = false;
        const bool ok = overwriteOpenHandle(
            adsHandle.get(),
            static_cast<std::uint64_t>(std::max<LONGLONG>(0, adsSize.QuadPart)),
            passes,
            options.verifyFinalPass,
            ioBuffer,
            stopToken,
            nullptr,
            adsErr,
            cancelled
        );
        adsHandle.reset();

        if (cancelled) {
            outcome.status = FileStatus::Skipped;
            outcome.message = "Операция отменена пользователем";
            ioBuffer.wipe();
            return outcome;
        }
        if (!ok) {
            if (hooks.onLog) {
                hooks.onLog(LogLevel::Warning, "Ошибка затирания ADS " + wideToUtf8(streamName) + ": " + adsErr);
            }
            continue;
        }

        ::DeleteFileW(adsExtPath.c_str());
        ++outcome.adsWiped;
        if (hooks.onLog) {
            hooks.onLog(LogLevel::Info, "Затёрт и удалён ADS: " + pathToUtf8(path) + wideToUtf8(streamName));
        }
    }

    UniqueHandle fileHandle(::CreateFileW(
        extPath.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr
    ));
    if (!fileHandle.valid()) {
        outcome.status = FileStatus::Error;
        outcome.message = "Не удалось открыть файл: " + formatWinError(::GetLastError());
        ioBuffer.wipe();
        return outcome;
    }

    BY_HANDLE_FILE_INFORMATION fileInfo{};
    if (::GetFileInformationByHandle(fileHandle.get(), &fileInfo) == 0) {
        outcome.status = FileStatus::Error;
        outcome.message = "GetFileInformationByHandle: " + formatWinError(::GetLastError());
        ioBuffer.wipe();
        return outcome;
    }
    if ((fileInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Открытие отклонено: обнаружена точка повторной обработки";
        ioBuffer.wipe();
        return outcome;
    }
    if ((fileInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Открытие отклонено: объект является каталогом";
        ioBuffer.wipe();
        return outcome;
    }
    if (fileInfo.nNumberOfLinks > 1 && hooks.onLog) {
        hooks.onLog(
            LogLevel::Warning,
            pathToUtf8(path) + ": файл имеет жёсткие ссылки (" + std::to_string(fileInfo.nNumberOfLinks) + ")"
        );
    }

    LARGE_INTEGER sizeLi{};
    if (::GetFileSizeEx(fileHandle.get(), &sizeLi) == 0) {
        outcome.status = FileStatus::Error;
        outcome.message = "GetFileSizeEx: " + formatWinError(::GetLastError());
        ioBuffer.wipe();
        return outcome;
    }

    std::string ioErr;
    bool cancelled = false;
    const bool overwritten = overwriteOpenHandle(
        fileHandle.get(),
        static_cast<std::uint64_t>(std::max<LONGLONG>(0, sizeLi.QuadPart)),
        passes,
        options.verifyFinalPass,
        ioBuffer,
        stopToken,
        &hooks,
        ioErr,
        cancelled
    );
    fileHandle.reset();
    ioBuffer.wipe();

    if (cancelled) {
        outcome.status = FileStatus::Skipped;
        outcome.message = "Операция отменена пользователем";
        return outcome;
    }
    if (!overwritten) {
        outcome.status = FileStatus::Error;
        outcome.message = ioErr;
        return outcome;
    }

    const std::wstring targetToDelete = renameToRandomSibling(path, extPath);
    if (::DeleteFileW(targetToDelete.c_str()) == 0) {
        outcome.status = FileStatus::Error;
        outcome.message = "Файл перезаписан, но не удалён: " + formatWinError(::GetLastError());
        return outcome;
    }

    outcome.status = FileStatus::Deleted;
    outcome.message = options.verifyFinalPass ? "Перезаписан, проверен и удалён" : "Перезаписан и удалён";
    if (outcome.adsWiped > 0) {
        outcome.message += " (ADS: " + std::to_string(outcome.adsWiped) + ")";
    }
    return outcome;
}

bool removeEmptyDirectorySecure(
    const std::filesystem::path& dirPath,
    bool dryRun,
    std::string& errorOut
) {
    const std::wstring extPath = toExtendedPath(dirPath);
    const DWORD attrs = ::GetFileAttributesW(extPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        errorOut = "Каталог недоступен: " + formatWinError(::GetLastError());
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        errorOut = "Точка повторной обработки каталога пропущена";
        return false;
    }
    if (dryRun) {
        return true;
    }

    if ((attrs & FILE_ATTRIBUTE_READONLY) != 0) {
        ::SetFileAttributesW(extPath.c_str(), attrs & ~static_cast<DWORD>(FILE_ATTRIBUTE_READONLY));
    }

    const std::wstring targetToRemove = renameToRandomSibling(dirPath, extPath);
    if (::RemoveDirectoryW(targetToRemove.c_str()) == 0) {
        errorOut = "Не удалось удалить каталог: " + formatWinError(::GetLastError());
        return false;
    }
    return true;
}

} // namespace swt
