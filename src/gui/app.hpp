#pragma once

#include "swcore/types.hpp"
#include "swcore/wipe_engine.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace swt::ui {

struct TargetRow {
    std::filesystem::path path;
    std::string displayPath;
    bool isDirectory = false;
    bool isSymlink = false;
    std::uint64_t sizeBytes = 0;
    FileStatus status = FileStatus::Pending;
    std::string details;
    bool selected = false;
};

struct LogEntry {
    std::string timestamp;
    LogLevel level = LogLevel::Info;
    std::string text;
};

class WipeApp {
public:
    explicit WipeApp(std::function<void()> wakeUiCallback, void* nativeWindowHandle = nullptr);
    ~WipeApp();

    WipeApp(const WipeApp&) = delete;
    WipeApp& operator=(const WipeApp&) = delete;

    void onDropPaths(const std::vector<std::filesystem::path>& paths);
    bool requestClose();
    [[nodiscard]] bool shouldExit() const noexcept { return exitApproved_; }

    void renderFrame();

private:
    struct PendingEvents {
        bool hasProgress = false;
        ProgressUpdate latestProgress{};
        std::vector<FileResult> fileResults;
        std::vector<std::pair<LogLevel, std::string>> logs;
        bool hasSummary = false;
        WipeSummary summary{};
    };

    void drainWorkerEvents();
    void startWorker(ScanResult plan, WipeOptions options);
    void cancelWorker();

    int addTargetPaths(const std::vector<std::filesystem::path>& paths);
    void removeSelectedRows();
    void clearRows();
    void loadScanPlan(const ScanResult& plan);
    void updateRowStatus(const FileResult& result);
    void rebuildRowIndex();

    void handleStartClicked();
    void appendLog(LogLevel level, const std::string& message);

    void renderToolbar();
    void renderTargetTable(float height);
    void renderSettingsPanel();
    void renderProgressPanel();
    void renderBottomTabs();
    void renderLimitationsContent();
    void renderModals();

    [[nodiscard]] WipeOptions currentOptions() const;
    static std::string makePathKey(const std::filesystem::path& p);
    static std::string formatBytes(std::uint64_t bytes);
    static const char* statusText(FileStatus status);
    static std::string currentTimeString();

    WipeEngine engine_;
    std::function<void()> wakeUi_;
    void* nativeWindowHandle_ = nullptr;

    std::vector<TargetRow> rows_;
    std::unordered_map<std::string, std::size_t> keyToRow_;

    int profileIndex_ = 1;
    int blockSizeIndex_ = 2;
    bool verifyFinalPass_ = false;
    bool dryRun_ = false;

    std::atomic<bool> running_{false};
    bool cancelRequested_ = false;
    std::jthread worker_;

    std::mutex eventMutex_;
    PendingEvents pending_;

    float fileProgress_ = 0.0f;
    float overallProgress_ = 0.0f;
    std::string stageText_ = "Ожидание запуска";

    std::deque<LogEntry> logs_;
    bool autoScrollLog_ = true;

    bool openConfirmModal_ = false;
    bool confirmChecked_ = false;
    ScanResult pendingPlan_;
    WipeOptions pendingOptions_;

    bool openLimitationsModal_ = false;
    bool openAlertModal_ = false;
    std::string alertTitle_;
    std::string alertMessage_;

    bool openCloseConfirmModal_ = false;
    bool exitApproved_ = false;
};

} // namespace swt::ui
