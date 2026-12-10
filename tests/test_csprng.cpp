#include "swcore/csprng.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

TEST_CASE("fillRandomBytes produces non-trivial independent output", "[csprng]") {
    std::vector<std::uint8_t> a(1024, 0);
    std::vector<std::uint8_t> b(1024, 0);
    std::string err;

    REQUIRE(swt::fillRandomBytes(a, &err));
    REQUIRE(err.empty());
    REQUIRE(swt::fillRandomBytes(b, &err));
    REQUIRE(err.empty());

    REQUIRE(a != b);
    REQUIRE_FALSE(std::ranges::all_of(a, [](std::uint8_t v) { return v == 0U; }));

    std::array<bool, 256> seen{};
    for (std::uint8_t v : a) {
        seen[v] = true;
    }
    const auto uniqueCount = std::ranges::count(seen, true);
    REQUIRE(uniqueCount > 150);
}

TEST_CASE("generateRandomHex returns exact lowercase hex length", "[csprng]") {
    const std::string h1 = swt::generateRandomHex(16);
    const std::string h2 = swt::generateRandomHex(16);

    REQUIRE(h1.size() == 32);
    REQUIRE(h2.size() == 32);
    REQUIRE(h1 != h2);
    REQUIRE(std::ranges::all_of(h1, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    }));
}
