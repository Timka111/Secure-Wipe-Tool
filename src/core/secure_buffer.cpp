#include "swcore/secure_buffer.hpp"

#include <new>
#include <utility>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
#include <strings.h>
#include <string.h>
#endif

namespace swt {

void secureZeroMemory(void* ptr, std::size_t size) noexcept {
    if (ptr == nullptr || size == 0) {
        return;
    }

#if defined(_WIN32)
    ::SecureZeroMemory(ptr, size);
#elif defined(__GLIBC__) && ((__GLIBC__ > 2) || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 25))
    ::explicit_bzero(ptr, size);
#elif defined(__FreeBSD__) || defined(__OpenBSD__)
    ::explicit_bzero(ptr, size);
#else
    volatile auto* p = static_cast<volatile unsigned char*>(ptr);
    while (size-- > 0) {
        *p++ = 0;
    }
#if defined(__GNUC__) || defined(__clang__)
    asm volatile("" : : "r"(ptr) : "memory");
#endif
#endif
}

SecureBuffer::SecureBuffer(std::size_t size) {
    if (size > 0) {
        data_ = new std::uint8_t[size];
        size_ = size;
        secureZeroMemory(data_, size_);
    }
}

SecureBuffer::~SecureBuffer() noexcept {
    clear();
}

SecureBuffer::SecureBuffer(SecureBuffer&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)) {}

SecureBuffer& SecureBuffer::operator=(SecureBuffer&& other) noexcept {
    if (this != &other) {
        clear();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

void SecureBuffer::resize(std::size_t newSize) {
    if (newSize == size_) {
        return;
    }
    if (newSize == 0) {
        clear();
        return;
    }
    auto* fresh = new std::uint8_t[newSize];
    secureZeroMemory(fresh, newSize);
    clear();
    data_ = fresh;
    size_ = newSize;
}

void SecureBuffer::wipe() noexcept {
    secureZeroMemory(data_, size_);
}

void SecureBuffer::clear() noexcept {
    if (data_ != nullptr) {
        secureZeroMemory(data_, size_);
        delete[] data_;
        data_ = nullptr;
        size_ = 0;
    }
}

} // namespace swt
