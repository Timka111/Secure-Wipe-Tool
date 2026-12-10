#include "swcore/path_guard.hpp"

#include <algorithm>
#include <cstdlib>
#include <cwctype>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace swt {

namespace {

std::filesystem::path normalizePath(const std::filesystem::path& input) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(input, ec);
    if (ec) {
        abs = input;
    }

#if defined(_WIN32)
    auto ws = abs.wstring();
    if (ws.starts_with(L"\\\\?\\")) {
        ws.erase(0, 4);
        abs = std::filesystem::path(ws);
    }
#endif

    abs = abs.lexically_normal();

    auto native = abs.native();
    const auto root = abs.root_path().native();
    while (native.size() > root.size() &&
           (native.back() == std::filesystem::path::preferred_separator || native.back() == '/')) {
        native.pop_back();
    }
    return std::filesystem::path(native);
}

std::filesystem::path::string_type comparableKey(const std::filesystem::path& p) {
    auto s = p.native();
#if defined(_WIN32)
    std::ranges::transform(s, s.begin(), [](wchar_t ch) {
        if (ch == L'/') {
            return L'\\';
        }
        return static_cast<wchar_t>(std::towlower(ch));
    });
#endif
    return s;
}

bool pathsEqual(const std::filesystem::path& a, const std::filesystem::path& b) {
    return comparableKey(a) == comparableKey(b);
}

bool isSameOrChild(const std::filesystem::path& candidate, const std::filesystem::path& base) {
    const auto candKey = comparableKey(candidate);
    const auto baseKey = comparableKey(base);
    if (candKey == baseKey) {
        return true;
    }
    if (candKey.size() <= baseKey.size() || !candKey.starts_with(baseKey)) {
        return false;
    }
    const auto sep = std::filesystem::path::preferred_separator;
    return baseKey.back() == sep || candKey[baseKey.size()] == sep;
}

#if defined(_WIN32)
std::wstring getEnvRaw(const wchar_t* name) {
    const DWORD len = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (len == 0) {
        return {};
    }
    std::wstring buf(len, L'\0');
    const DWORD written = ::GetEnvironmentVariableW(name, buf.data(), len);
    if (written == 0) {
        return {};
    }
    buf.resize(written);
    return buf;
}

std::filesystem::path getEnvPath(const wchar_t* name) {
    const auto raw = getEnvRaw(name);
    if (raw.empty()) {
        return {};
    }
    return normalizePath(std::filesystem::path(raw));
}
#else
std::filesystem::path getEnvPath(const char* name) {
    const char* val = std::getenv(name);
    if (val == nullptr || val[0] == '\0') {
        return {};
    }
    return normalizePath(std::filesystem::path(val));
}
#endif

void appendIfNonEmpty(std::vector<std::filesystem::path>& list, const std::filesystem::path& p) {
    if (!p.empty()) {
        list.push_back(normalizePath(p));
    }
}

} // namespace

PathGuard::PathGuard() {
#if defined(_WIN32)
    const auto sysDriveRaw = getEnvRaw(L"SystemDrive");
    const auto driveRoot = sysDriveRaw.empty()
        ? std::filesystem::path(L"C:\\")
        : normalizePath(std::filesystem::path(sysDriveRaw + L"\\"));
    const auto sysRoot = getEnvPath(L"SystemRoot");
    const auto progFiles = getEnvPath(L"ProgramFiles");
    const auto progFiles86 = getEnvPath(L"ProgramFiles(x86)");
    const auto progData = getEnvPath(L"ProgramData");
    const auto userProfile = getEnvPath(L"USERPROFILE");
    const auto tempDir = getEnvPath(L"TEMP");
    const auto tmpDir = getEnvPath(L"TMP");

    appendIfNonEmpty(protectedExact_, driveRoot);
    appendIfNonEmpty(protectedExact_, driveRoot / L"Users");
    appendIfNonEmpty(protectedExact_, userProfile);
    appendIfNonEmpty(protectedExact_, tempDir);
    appendIfNonEmpty(protectedExact_, tmpDir);

    appendIfNonEmpty(protectedSubtrees_, sysRoot.empty() ? driveRoot / L"Windows" : sysRoot);
    appendIfNonEmpty(protectedSubtrees_, progFiles.empty() ? driveRoot / L"Program Files" : progFiles);
    appendIfNonEmpty(protectedSubtrees_, progFiles86);
    appendIfNonEmpty(protectedSubtrees_, progData.empty() ? driveRoot / L"ProgramData" : progData);
    appendIfNonEmpty(protectedSubtrees_, driveRoot / L"Boot");
    appendIfNonEmpty(protectedSubtrees_, driveRoot / L"Recovery");
    appendIfNonEmpty(protectedSubtrees_, driveRoot / L"System Volume Information");
    appendIfNonEmpty(protectedSubtrees_, driveRoot / L"$Recycle.Bin");
#else
    const auto home = getEnvPath("HOME");
    for (const char* exact : {"/", "/home", "/tmp", "/var", "/var/tmp", "/opt", "/srv", "/mnt", "/media"}) {
        protectedExact_.push_back(normalizePath(exact));
    }
    appendIfNonEmpty(protectedExact_, home);

    for (const char* subtree : {
             "/bin", "/boot", "/dev", "/etc", "/lib", "/lib32", "/lib64", "/libx32",
             "/proc", "/root", "/run", "/sbin", "/sys", "/usr"
         }) {
        protectedSubtrees_.push_back(normalizePath(subtree));
    }
#endif
}

PathCheckResult PathGuard::check(const std::filesystem::path& target) const {
    if (target.empty()) {
        return {false, "Пустой путь"};
    }

    std::vector<std::filesystem::path> variants;
    variants.push_back(normalizePath(target));

    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(target, ec);
    if (!ec) {
        const auto normCanonical = normalizePath(canonical);
        if (!pathsEqual(normCanonical, variants.front())) {
            variants.push_back(normCanonical);
        }
    }

    for (const auto& candidate : variants) {
        if (candidate == candidate.root_path()) {
            return {false, "Запрещено удаление корневого каталога диска/файловой системы"};
        }

        for (const auto& exact : protectedExact_) {
            if (pathsEqual(candidate, exact)) {
                return {false, "Каталог защищён от удаления по умолчанию"};
            }
            if (isSameOrChild(exact, candidate)) {
                return {false, "Путь содержит защищённый системный или пользовательский каталог"};
            }
        }

        for (const auto& subtree : protectedSubtrees_) {
            if (isSameOrChild(candidate, subtree)) {
                return {false, "Путь находится внутри защищённого системного каталога"};
            }
            if (isSameOrChild(subtree, candidate)) {
                return {false, "Путь содержит защищённый системный каталог"};
            }
        }
    }

    return {true, {}};
}

} // namespace swt
