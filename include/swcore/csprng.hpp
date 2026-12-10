#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace swt {

bool fillRandomBytes(std::span<std::uint8_t> out, std::string* errorOut = nullptr) noexcept;
std::string generateRandomHex(std::size_t byteCount);

} // namespace swt
