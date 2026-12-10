#include "swcore/csprng.hpp"
#include "swcore/secure_buffer.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/random.h>
#include <unistd.h>
#endif

namespace swt {

namespace {

#if !defined(_WIN32)
bool readUrandom(std::span<std::uint8_t> out, std::string* errorOut) noexcept {
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errorOut != nullptr) {
            *errorOut = std::string("open(/dev/urandom) failed: ") + std::strerror(errno);
        }
        return false;
    }

    std::size_t offset = 0;
    while (offset < out.size()) {
        const ssize_t n = ::read(fd, out.data() + offset, out.size() - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errorOut != nullptr) {
                *errorOut = std::string("read(/dev/urandom) failed: ") + std::strerror(errno);
            }
            ::close(fd);
            return false;
        }
        if (n == 0) {
            if (errorOut != nullptr) {
                *errorOut = "unexpected EOF on /dev/urandom";
            }
            ::close(fd);
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }

    ::close(fd);
    return true;
}
#endif

} // namespace

bool fillRandomBytes(std::span<std::uint8_t> out, std::string* errorOut) noexcept {
    if (out.empty()) {
        return true;
    }

#if defined(_WIN32)
    std::size_t offset = 0;
    constexpr std::size_t kMaxChunk = static_cast<std::size_t>(std::numeric_limits<ULONG>::max());
    while (offset < out.size()) {
        const auto chunk = static_cast<ULONG>(std::min(out.size() - offset, kMaxChunk));
        const NTSTATUS status = ::BCryptGenRandom(
            nullptr,
            out.data() + offset,
            chunk,
            BCRYPT_USE_SYSTEM_PREFERRED_RNG
        );
        if (status < 0) {
            if (errorOut != nullptr) {
                *errorOut = "BCryptGenRandom failed (NTSTATUS=" + std::to_string(static_cast<long>(status)) + ")";
            }
            return false;
        }
        offset += static_cast<std::size_t>(chunk);
    }
    return true;
#else
    std::size_t offset = 0;
    while (offset < out.size()) {
        const ssize_t n = ::getrandom(out.data() + offset, out.size() - offset, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == ENOSYS) {
                return readUrandom(out.subspan(offset), errorOut);
            }
            if (errorOut != nullptr) {
                *errorOut = std::string("getrandom failed: ") + std::strerror(errno);
            }
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }
    return true;
#endif
}

std::string generateRandomHex(std::size_t byteCount) {
    static constexpr char kHex[] = "0123456789abcdef";
    SecureBuffer buf(byteCount);
    std::string err;
    if (!fillRandomBytes(buf.span(), &err)) {
        throw std::runtime_error("CSPRNG failure: " + err);
    }

    std::string result;
    result.reserve(byteCount * 2U);
    for (std::uint8_t byte : buf.span()) {
        result.push_back(kHex[(byte >> 4U) & 0x0FU]);
        result.push_back(kHex[byte & 0x0FU]);
    }
    return result;
}

} // namespace swt
