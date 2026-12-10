#include "swcore/path_guard.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

TEST_CASE("PathGuard blocks critical system directories", "[path_guard]") {
    swt::PathGuard guard;

    REQUIRE_FALSE(guard.check(std::filesystem::path{}).allowed);

#if defined(_WIN32)
    REQUIRE_FALSE(guard.check(std::filesystem::path(L"C:\\")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path(L"C:\\Windows")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path(L"C:\\Windows\\System32\\cmd.exe")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path(L"c:/windows/notepad.exe")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path(L"C:\\Program Files")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path(L"C:\\Users")).allowed);
#else
    REQUIRE_FALSE(guard.check(std::filesystem::path("/")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path("/etc")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path("/etc/passwd")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path("/usr/bin/sh")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path("/tmp")).allowed);
    REQUIRE_FALSE(guard.check(std::filesystem::path("/home")).allowed);
#endif
}

TEST_CASE("PathGuard permits subdirectories inside system temp directory", "[path_guard]") {
    swt::PathGuard guard;
    const auto safeCandidate = std::filesystem::temp_directory_path() / "swt_guard_test_subdir" / "sample.bin";
    REQUIRE(guard.check(safeCandidate).allowed);
}
