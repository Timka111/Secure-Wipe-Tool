#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace swt {

class Sha256 {
public:
    using Digest = std::array<std::uint8_t, 32>;

    Sha256() noexcept;
    ~Sha256() noexcept;

    void reset() noexcept;
    void update(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] Digest finalize() noexcept;

private:
    void transform(const std::uint8_t block[64]) noexcept;

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t bufferLen_ = 0;
    std::uint64_t totalBits_ = 0;
};

} // namespace swt
