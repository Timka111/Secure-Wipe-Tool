#include "swcore/csprng.hpp"
#include "swcore/wipe_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

class TempDir {
public:
    TempDir() {
        const auto base = std::filesystem::temp_directory_path();
        path_ = base / ("swt_test_" + swt::generateRandomHex(8));
        std::filesystem::create_directories(path_);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

void writeBinaryFile(const std::filesystem::path& p, const std::string& content) {
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    REQUIRE(ofs.is_open());
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    REQUIRE(ofs.good());
}

std::string readBinaryFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.is_open());
    return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("WipeEngine wipes single files across profiles and verification", "[wipe_engine]") {
    TempDir dir;
    swt::WipeEngine engine;

    const std::vector<swt::WipeProfile> profiles = {
        swt::WipeProfile::SingleRandom,
        swt::WipeProfile::RandomAndZero,
        swt::WipeProfile::DoD522022M,
        swt::WipeProfile::MultiRandomZero
    };

    for (std::size_t i = 0; i < profiles.size(); ++i) {
        const auto filePath = dir.path() / ("payload_" + std::to_string(i) + ".bin");
        writeBinaryFile(filePath, std::string(131077, static_cast<char>('A' + i)));

        swt::WipeOptions opts;
        opts.profile = profiles[i];
        opts.blockSize = 16384;
        opts.verifyFinalPass = (i % 2 == 0);

        const auto plan = engine.scanTargets({filePath}, opts);
        REQUIRE(plan.files.size() == 1);

        std::stop_source stopSrc;
        std::vector<swt::FileStatus> observed;
        swt::WipeCallbacks cb;
        cb.onFileStatus = [&](const swt::FileResult& r) { observed.push_back(r.status); };

        const auto summary = engine.execute(plan, opts, stopSrc.get_token(), cb);
        REQUIRE(summary.deletedFiles == 1);
        REQUIRE(summary.errorItems == 0);
        REQUIRE_FALSE(summary.cancelled);
        REQUIRE_FALSE(std::filesystem::exists(filePath));
        REQUIRE_FALSE(observed.empty());
        REQUIRE(observed.back() == swt::FileStatus::Deleted);
    }

    REQUIRE(std::filesystem::is_empty(dir.path()));
}

TEST_CASE("WipeEngine Dry-Run preserves file contents", "[wipe_engine]") {
    TempDir dir;
    const auto filePath = dir.path() / "keep_me.txt";
    const std::string payload = "sensitive content that must remain intact during dry-run";
    writeBinaryFile(filePath, payload);

    swt::WipeEngine engine;
    swt::WipeOptions opts;
    opts.dryRun = true;
    opts.profile = swt::WipeProfile::DoD522022M;
    opts.verifyFinalPass = true;

    const auto plan = engine.scanTargets({filePath}, opts);
    std::stop_source stopSrc;
    const auto summary = engine.execute(plan, opts, stopSrc.get_token());

    REQUIRE(summary.dryRun);
    REQUIRE(summary.deletedFiles == 0);
    REQUIRE(summary.errorItems == 0);
    REQUIRE(std::filesystem::exists(filePath));
    REQUIRE(readBinaryFile(filePath) == payload);
}

TEST_CASE("WipeEngine handles empty file and recursive Unicode directory tree", "[wipe_engine]") {
    TempDir dir;
    const auto sub = dir.path() / std::filesystem::path(u8"каталог_тест") / std::filesystem::path(u8"вложенный");
    std::filesystem::create_directories(sub);

    const auto emptyFile = sub / std::filesystem::path(u8"пустой.dat");
    const auto dataFile = sub / std::filesystem::path(u8"документ_αβγ.txt");
    writeBinaryFile(emptyFile, "");
    writeBinaryFile(dataFile, std::string(40960, 'X'));

    swt::WipeEngine engine;
    swt::WipeOptions opts;
    opts.profile = swt::WipeProfile::RandomAndZero;
    opts.blockSize = 8192;
    opts.verifyFinalPass = true;

    const auto rootTarget = dir.path() / std::filesystem::path(u8"каталог_тест");
    const auto plan = engine.scanTargets({rootTarget}, opts);
    REQUIRE(plan.hasRecursiveDirs);
    REQUIRE(plan.files.size() == 2);
    REQUIRE(plan.directories.size() == 2);

    std::stop_source stopSrc;
    const auto summary = engine.execute(plan, opts, stopSrc.get_token());

    REQUIRE(summary.deletedFiles == 2);
    REQUIRE(summary.deletedDirs == 2);
    REQUIRE(summary.errorItems == 0);
    REQUIRE_FALSE(std::filesystem::exists(rootTarget));
}

TEST_CASE("WipeEngine supports mid-operation cancellation", "[wipe_engine]") {
    TempDir dir;
    const auto bigFile = dir.path() / "cancel_target.bin";
    writeBinaryFile(bigFile, std::string(1024U * 1024U * 2U, 'M'));

    swt::WipeEngine engine;
    swt::WipeOptions opts;
    opts.profile = swt::WipeProfile::MultiRandomZero;
    opts.blockSize = 16384;

    const auto plan = engine.scanTargets({bigFile}, opts);
    std::stop_source stopSrc;

    int progressCalls = 0;
    swt::WipeCallbacks cb;
    cb.onProgress = [&](const swt::ProgressUpdate&) {
        ++progressCalls;
        if (progressCalls >= 3) {
            stopSrc.request_stop();
        }
    };

    const auto summary = engine.execute(plan, opts, stopSrc.get_token(), cb);
    REQUIRE(summary.cancelled);
    REQUIRE(summary.deletedFiles == 0);
    REQUIRE(std::filesystem::exists(bigFile));
}

TEST_CASE("WipeEngine blocks protected system paths", "[wipe_engine]") {
    swt::WipeEngine engine;
    swt::WipeOptions opts;
    opts.dryRun = false;

#if defined(_WIN32)
    const std::filesystem::path protectedPath(L"C:\\Windows\\System32\\kernel32.dll");
#else
    const std::filesystem::path protectedPath("/etc/passwd");
#endif

    const auto plan = engine.scanTargets({protectedPath}, opts);
    REQUIRE(plan.files.empty());
    REQUIRE(plan.blockedPaths.size() == 1);

    std::stop_source stopSrc;
    const auto summary = engine.execute(plan, opts, stopSrc.get_token());
    REQUIRE(summary.deletedFiles == 0);
    REQUIRE(summary.skippedItems == 1);
}

#if defined(_WIN32)
TEST_CASE("WipeEngine detects and wipes NTFS Alternate Data Streams and read-only files", "[wipe_engine][windows]") {
    TempDir dir;
    const auto filePath = dir.path() / "ads_host.txt";
    writeBinaryFile(filePath, "main stream payload");

    const std::wstring adsPath = filePath.wstring() + L":secret_stream";
    HANDLE hAds = ::CreateFileW(
        adsPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    REQUIRE(hAds != INVALID_HANDLE_VALUE);
    const std::string adsData = "hidden alternate stream contents 1234567890";
    DWORD written = 0;
    REQUIRE(::WriteFile(hAds, adsData.data(), static_cast<DWORD>(adsData.size()), &written, nullptr) != 0);
    REQUIRE(written == adsData.size());
    ::CloseHandle(hAds);

    REQUIRE(::SetFileAttributesW(filePath.wstring().c_str(), FILE_ATTRIBUTE_READONLY) != 0);

    swt::WipeEngine engine;

    {
        swt::WipeOptions dryOpts;
        dryOpts.dryRun = true;
        const auto plan = engine.scanTargets({filePath}, dryOpts);
        std::stop_source stopSrc;
        const auto drySummary = engine.execute(plan, dryOpts, stopSrc.get_token());
        REQUIRE(drySummary.adsWiped >= 1);
        REQUIRE(std::filesystem::exists(filePath));
    }

    {
        swt::WipeOptions opts;
        opts.profile = swt::WipeProfile::RandomAndZero;
        opts.verifyFinalPass = true;
        const auto plan = engine.scanTargets({filePath}, opts);
        std::stop_source stopSrc;
        const auto summary = engine.execute(plan, opts, stopSrc.get_token());
        REQUIRE(summary.deletedFiles == 1);
        REQUIRE(summary.adsWiped >= 1);
        REQUIRE(summary.errorItems == 0);
        REQUIRE_FALSE(std::filesystem::exists(filePath));
    }
}
#else
TEST_CASE("WipeEngine never follows symbolic links on Linux", "[wipe_engine][linux]") {
    TempDir dir;
    const auto targetFile = dir.path() / "real_target.txt";
    const auto linkFile = dir.path() / "symlink_entry";
    const std::string expected = "must not be overwritten via symlink";
    writeBinaryFile(targetFile, expected);
    std::filesystem::create_symlink(targetFile, linkFile);

    swt::WipeEngine engine;
    swt::WipeOptions opts;
    opts.profile = swt::WipeProfile::SingleRandom;

    const auto plan = engine.scanTargets({linkFile}, opts);
    REQUIRE(plan.files.size() == 1);
    REQUIRE(plan.files[0].isSymlink);

    std::stop_source stopSrc;
    const auto summary = engine.execute(plan, opts, stopSrc.get_token());
    REQUIRE(summary.deletedFiles == 0);
    REQUIRE(summary.skippedItems == 1);
    REQUIRE(std::filesystem::exists(targetFile));
    REQUIRE(readBinaryFile(targetFile) == expected);
}
#endif
