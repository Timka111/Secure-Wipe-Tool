#include "swcore/sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace {

std::string toHex(const swt::Sha256::Digest& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(digest.size() * 2U);
    for (std::uint8_t b : digest) {
        out.push_back(kHex[(b >> 4U) & 0x0FU]);
        out.push_back(kHex[b & 0x0FU]);
    }
    return out;
}

std::string hashString(std::string_view text) {
    swt::Sha256 h;
    h.update(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(text.data()),
        text.size()
    ));
    return toHex(h.finalize());
}

} // namespace

TEST_CASE("Sha256 matches FIPS 180-4 test vectors", "[sha256]") {
    REQUIRE(hashString("") ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    REQUIRE(hashString("abc") ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    REQUIRE(hashString("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST_CASE("Sha256 streaming chunks equal single update", "[sha256]") {
    const std::string payload(5000, 'Z');
    const std::string single = hashString(payload);

    swt::Sha256 streaming;
    std::size_t pos = 0;
    const std::size_t steps[] = {1, 7, 63, 64, 65, 129, 512};
    std::size_t stepIdx = 0;
    while (pos < payload.size()) {
        const std::size_t chunk = std::min(steps[stepIdx % 7U], payload.size() - pos);
        streaming.update(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(payload.data() + pos),
            chunk
        ));
        pos += chunk;
        ++stepIdx;
    }

    REQUIRE(toHex(streaming.finalize()) == single);
}
