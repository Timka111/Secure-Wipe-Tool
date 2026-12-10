#include "swcore/secure_buffer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>

TEST_CASE("secureZeroMemory clears raw buffer", "[secure_buffer]") {
    std::array<std::uint8_t, 128> raw{};
    raw.fill(0xA5);

    swt::secureZeroMemory(raw.data(), raw.size());
    REQUIRE(std::ranges::all_of(raw, [](std::uint8_t b) { return b == 0U; }));
}

TEST_CASE("SecureBuffer lifecycle and wipe semantics", "[secure_buffer]") {
    swt::SecureBuffer buf(256);
    REQUIRE(buf.size() == 256);
    REQUIRE_FALSE(buf.empty());
    REQUIRE(std::ranges::all_of(buf.span(), [](std::uint8_t b) { return b == 0U; }));

    std::ranges::fill(buf.span(), static_cast<std::uint8_t>(0x5A));
    buf.wipe();
    REQUIRE(std::ranges::all_of(buf.span(), [](std::uint8_t b) { return b == 0U; }));

    std::ranges::fill(buf.span(), static_cast<std::uint8_t>(0xCC));
    swt::SecureBuffer moved(std::move(buf));
    REQUIRE(buf.empty());
    REQUIRE(buf.data() == nullptr);
    REQUIRE(moved.size() == 256);
    REQUIRE(moved.data()[0] == 0xCC);

    moved.resize(64);
    REQUIRE(moved.size() == 64);
    REQUIRE(std::ranges::all_of(moved.span(), [](std::uint8_t b) { return b == 0U; }));

    moved.clear();
    REQUIRE(moved.empty());
    REQUIRE(moved.data() == nullptr);
}
