#include "app.hpp"
#include "file_dialogs.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <utility>

namespace swt::ui {

namespace {

constexpr std::array<WipeProfile, 4> kProfiles = {
    WipeProfile::SingleRandom,
    WipeProfile::RandomAndZero,
    WipeProfile::DoD522022M,
    WipeProfile::MultiRandomZero
};

constexpr std::array<std::size_t, 5> kBlockSizes = {
    64U * 1024U,
    256U * 1024U,
    1024U * 1024U,
    4U * 1024U * 1024U,
    8U * 1024U * 1024U
};

constexpr std::array<const char*, 5> kBlockSizeLabels = {
    "64 КиБ",
    "256 КиБ",
    "1 МиБ",
    "4 МиБ",
    "8 МиБ"
};

constexpr std::size_t kMaxLogEntries = 5000U;

ImVec4 statusColor(FileStatus status) {
    switch (status) {
    case FileStatus::Pending:
        return ImVec4(0.68f, 0.72f, 0.78f, 1.0f);
    case FileStatus::Wiping:
        return ImVec4(0.36f, 0.72f, 1.00f, 1.0f);
    case FileStatus::Deleted:
        return ImVec4(0.40f, 0.84f, 0.48f, 1.0f);
    case FileStatus::Skipped:
        return ImVec4(0.95f, 0.73f, 0.30f, 1.0f);
    case FileStatus::Error:
        return ImVec4(0.96f, 0.40f, 0.40f, 1.0f);
    }
    return ImVec4(0.85f, 0.85f, 0.85f, 1.0f);
}

ImVec4 logLevelColor(LogLevel level) {
    switch (level) {
    case LogLevel::Info:
        return ImVec4(0.84f, 0.88f, 0.92f, 1.0f);
    case LogLevel::Warning:
        return ImVec4(0.96f, 0.76f, 0.34f, 1.0f);
    case LogLevel::Error:
        return ImVec4(0.96f, 0.42f, 0.42f, 1.0f);
    }
    return ImVec4(0.85f, 0.85f, 0.85f, 1.0f);
}

const char* logLevelTag(LogLevel level) {
    switch (level) {
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warning:
        return "WARN";
    case LogLevel::Error:
        return "ERR ";
    }
    return "INFO";
}

} // namespace

WipeApp::WipeApp(std::function<void()> wakeUiCallback, void* nativeWindowHandle)
    : wakeUi_(std::move(wakeUiCallback)),
      nativeWindowHandle_(nativeWindowHandle) {
    appendLog(LogLevel::Info, "Готово к работе. Добавьте файлы/каталоги кнопками выше или перетащите их в окно.");
}

WipeApp::~WipeApp() {
    cancelWorker();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void WipeApp::onDropPaths(const std::vector<std::filesystem::path>& paths) {
    if (running_.load()) {
        return;
    }
    const int added = addTargetPaths(paths);
    if (added > 0) {
        appendLog(LogLevel::Info, "Добавлено объектов перетаскиванием: " + std::to_string(added));
    }
}

bool WipeApp::requestClose() {
    if (!running_.load()) {
        exitApproved_ = true;
        return true;
    }
    openCloseConfirmModal_ = true;
    if (wakeUi_) {
        wakeUi_();
    }
    return false;
}

void WipeApp::drainWorkerEvents() {
    PendingEvents batch;
    {
        std::lock_guard<std::mutex> lock(eventMutex_);
        batch.hasProgress = pending_.hasProgress;
        batch.latestProgress = pending_.latestProgress;
        pending_.hasProgress = false;

        batch.fileResults.swap(pending_.fileResults);
        batch.logs.swap(pending_.logs);

        batch.hasSummary = pending_.hasSummary;
        batch.summary = pending_.summary;
        pending_.hasSummary = false;
    }

    for (const auto& [level, msg] : batch.logs) {
        appendLog(level, msg);
    }

    for (const auto& res : batch.fileResults) {
        updateRowStatus(res);
    }

    if (batch.hasProgress) {
        const auto& u = batch.latestProgress;
        fileProgress_ = static_cast<float>(std::clamp(u.fileProgress, 0.0, 1.0));
        overallProgress_ = static_cast<float>(std::clamp(u.overallProgress, 0.0, 1.0));
        stageText_ = "[" + std::to_string(u.fileIndex) + "/" + std::to_string(u.totalFiles) + "] " +
                     pathToUtf8(u.currentPath.filename()) + " — " + u.stageText;
    }

    if (batch.hasSummary) {
        if (worker_.joinable()) {
            worker_.join();
        }
        running_.store(false);
        cancelRequested_ = false;

        const auto& s = batch.summary;
        std::string report;
        if (s.dryRun) {
            report = "Dry-Run завершён. Проверено/пропущено: " + std::to_string(s.skippedItems) +
                     ", ошибок: " + std::to_string(s.errorItems) +
                     ", найдено ADS: " + std::to_string(s.adsWiped) + ".";
        } else if (s.cancelled) {
            report = "Операция отменена. Удалено файлов: " + std::to_string(s.deletedFiles) +
                     ", каталогов: " + std::to_string(s.deletedDirs) +
                     ", пропущено: " + std::to_string(s.skippedItems) +
                     ", ошибок: " + std::to_string(s.errorItems) + ".";
        } else {
            report = "Завершено. Удалено файлов: " + std::to_string(s.deletedFiles) +
                     ", каталогов: " + std::to_string(s.deletedDirs) +
                     ", пропущено: " + std::to_string(s.skippedItems) +
                     ", ошибок: " + std::to_string(s.errorItems) +
                     ", ADS: " + std::to_string(s.adsWiped) + ".";
        }

        stageText_ = report;
        appendLog(s.errorItems > 0 ? LogLevel::Warning : LogLevel::Info, report);

        if (s.errorItems > 0) {
            alertTitle_ = "Завершено с ошибками";
            alertMessage_ = report + "\nПодробности приведены в таблице и журнале событий.";
            openAlertModal_ = true;
        }
    }
}

void WipeApp::startWorker(ScanResult plan, WipeOptions options) {
    if (running_.load()) {
        return;
    }
    if (worker_.joinable()) {
        worker_.join();
    }

    running_.store(true);
    cancelRequested_ = false;

    worker_ = std::jthread([this, plan = std::move(plan), options](std::stop_token stopToken) {
        WipeCallbacks cb;
        cb.onProgress = [this](const ProgressUpdate& update) {
            {
                std::lock_guard<std::mutex> lock(eventMutex_);
                pending_.latestProgress = update;
                pending_.hasProgress = true;
            }
            if (wakeUi_) {
                wakeUi_();
            }
        };
        cb.onFileStatus = [this](const FileResult& result) {
            {
                std::lock_guard<std::mutex> lock(eventMutex_);
                pending_.fileResults.push_back(result);
            }
            if (wakeUi_) {
                wakeUi_();
            }
        };
        cb.onLog = [this](LogLevel level, const std::string& msg) {
            {
                std::lock_guard<std::mutex> lock(eventMutex_);
                pending_.logs.emplace_back(level, msg);
            }
            if (wakeUi_) {
                wakeUi_();
            }
        };

        const WipeSummary summary = engine_.execute(plan, options, stopToken, cb);
        {
            std::lock_guard<std::mutex> lock(eventMutex_);
            pending_.summary = summary;
            pending_.hasSummary = true;
        }
        if (wakeUi_) {
            wakeUi_();
        }
    });
}

void WipeApp::cancelWorker() {
    if (worker_.joinable()) {
        worker_.request_stop();
    }
}

int WipeApp::addTargetPaths(const std::vector<std::filesystem::path>& paths) {
    int added = 0;
    for (const auto& raw : paths) {
        if (raw.empty()) {
            continue;
        }
        std::error_code ec;
        auto abs = std::filesystem::absolute(raw, ec);
        const auto normalized = (ec ? raw : abs).lexically_normal();

        const std::string key = makePathKey(normalized);
        if (keyToRow_.contains(key)) {
            continue;
        }

        const auto st = std::filesystem::symlink_status(normalized, ec);
        if (ec || !std::filesystem::exists(st)) {
            appendLog(LogLevel::Warning, "Путь недоступен или не существует: " + pathToUtf8(normalized));
            continue;
        }

        TargetRow row;
        row.path = normalized;
        row.displayPath = pathToUtf8(normalized);
        row.isSymlink = std::filesystem::is_symlink(st);
        row.isDirectory = !row.isSymlink && std::filesystem::is_directory(st);
        if (!row.isDirectory && !row.isSymlink && std::filesystem::is_regular_file(st)) {
            const auto sz = std::filesystem::file_size(normalized, ec);
            row.sizeBytes = ec ? 0U : static_cast<std::uint64_t>(sz);
        }
        row.status = FileStatus::Pending;

        keyToRow_[key] = rows_.size();
        rows_.push_back(std::move(row));
        ++added;
    }
    return added;
}

void WipeApp::removeSelectedRows() {
    std::vector<TargetRow> kept;
    kept.reserve(rows_.size());
    for (auto& r : rows_) {
        if (!r.selected) {
            kept.push_back(std::move(r));
        }
    }
    rows_ = std::move(kept);
    rebuildRowIndex();
}

void WipeApp::clearRows() {
    rows_.clear();
    keyToRow_.clear();
    fileProgress_ = 0.0f;
    overallProgress_ = 0.0f;
    stageText_ = "Ожидание запуска";
}

void WipeApp::loadScanPlan(const ScanResult& plan) {
    rows_.clear();
    keyToRow_.clear();
    rows_.reserve(plan.files.size() + plan.blockedPaths.size());

    for (const auto& entry : plan.files) {
        TargetRow row;
        row.path = entry.path;
        row.displayPath = pathToUtf8(entry.path);
        row.isDirectory = entry.isDirectory;
        row.isSymlink = entry.isSymlink;
        row.sizeBytes = entry.sizeBytes;
        row.status = FileStatus::Pending;
        rows_.push_back(std::move(row));
    }

    for (const auto& blocked : plan.blockedPaths) {
        TargetRow row;
        row.path = blocked;
        row.displayPath = pathToUtf8(blocked);
        row.status = FileStatus::Skipped;
        row.details = "Защищённый системный путь заблокирован";
        rows_.push_back(std::move(row));
    }

    rebuildRowIndex();
}

void WipeApp::updateRowStatus(const FileResult& result) {
    const std::string key = makePathKey(result.path);
    const auto it = keyToRow_.find(key);
    if (it == keyToRow_.end()) {
        TargetRow row;
        row.path = result.path;
        row.displayPath = pathToUtf8(result.path);
        row.status = result.status;
        row.details = result.message;
        keyToRow_[key] = rows_.size();
        rows_.push_back(std::move(row));
        return;
    }

    auto& row = rows_[it->second];
    row.status = result.status;
    row.details = result.message;
}

void WipeApp::rebuildRowIndex() {
    keyToRow_.clear();
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        keyToRow_[makePathKey(rows_[i].path)] = i;
    }
}

void WipeApp::handleStartClicked() {
    if (running_.load()) {
        return;
    }
    if (rows_.empty()) {
        alertTitle_ = "Список пуст";
        alertMessage_ = "Добавьте хотя бы один файл или каталог перед запуском.";
        openAlertModal_ = true;
        return;
    }

    const WipeOptions options = currentOptions();
    std::vector<std::filesystem::path> roots;
    roots.reserve(rows_.size());
    for (const auto& r : rows_) {
        roots.push_back(r.path);
    }

    ScanResult plan = engine_.scanTargets(roots, options);
    for (const auto& warn : plan.warnings) {
        appendLog(LogLevel::Warning, warn);
    }

    if (plan.files.empty() && plan.directories.empty()) {
        if (!plan.blockedPaths.empty()) {
            alertTitle_ = "Пути заблокированы";
            alertMessage_ = "Все выбранные пути относятся к защищённым системным каталогам и были отклонены.";
        } else {
            alertTitle_ = "Нет объектов";
            alertMessage_ = "Не найдено доступных файлов или каталогов для обработки.";
        }
        openAlertModal_ = true;
        return;
    }

    if (!options.dryRun) {
        pendingPlan_ = std::move(plan);
        pendingOptions_ = options;
        confirmChecked_ = false;
        openConfirmModal_ = true;
        return;
    }

    loadScanPlan(plan);
    fileProgress_ = 0.0f;
    overallProgress_ = 0.0f;
    stageText_ = "Запуск Dry-Run...";
    appendLog(
        LogLevel::Info,
        "Старт операции (Dry-Run, профиль: " + profileLabel(options.profile) +
            ", файлов: " + std::to_string(plan.files.size()) +
            ", каталогов: " + std::to_string(plan.directories.size()) + ")"
    );
    startWorker(std::move(plan), options);
}

void WipeApp::appendLog(LogLevel level, const std::string& message) {
    logs_.push_back(LogEntry{currentTimeString(), level, message});
    while (logs_.size() > kMaxLogEntries) {
        logs_.pop_front();
    }
}

void WipeApp::renderFrame() {
    drainWorkerEvents();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);

    constexpr ImGuiWindowFlags kRootFlags =
        ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
    ImGui::Begin("##MainRoot", nullptr, kRootFlags);
    ImGui::PopStyleVar(2);

    renderToolbar();
    ImGui::Spacing();

    const float availH = ImGui::GetContentRegionAvail().y;
    const float fixedPanelsH = 210.0f;
    const float remainingH = std::max(200.0f, availH - fixedPanelsH);
    const float tableH = std::max(140.0f, remainingH * 0.56f);

    renderTargetTable(tableH);
    ImGui::Spacing();
    renderSettingsPanel();
    ImGui::Spacing();
    renderProgressPanel();
    ImGui::Spacing();
    renderBottomTabs();

    renderModals();
    ImGui::End();
}

void WipeApp::renderToolbar() {
    const bool busy = running_.load();

    ImGui::BeginDisabled(busy);
    if (ImGui::Button("Добавить файлы...")) {
        const auto res = openFilesDialog(nativeWindowHandle_);
        if (!res.error.empty()) {
            appendLog(LogLevel::Warning, res.error);
        } else if (!res.paths.empty()) {
            const int added = addTargetPaths(res.paths);
            appendLog(LogLevel::Info, "Добавлено файлов: " + std::to_string(added));
        }
    }
    ImGui::SameLine();

    if (ImGui::Button("Добавить папку...")) {
        std::string err;
        const auto dir = openDirectoryDialog(&err, nativeWindowHandle_);
        if (!err.empty()) {
            appendLog(LogLevel::Warning, err);
        } else if (dir.has_value()) {
            const int added = addTargetPaths({*dir});
            if (added > 0) {
                appendLog(LogLevel::Info, "Добавлен каталог: " + pathToUtf8(*dir));
            }
        }
    }
    ImGui::SameLine();

    const bool hasSelection = std::ranges::any_of(rows_, [](const TargetRow& r) { return r.selected; });
    ImGui::BeginDisabled(!hasSelection);
    if (ImGui::Button("Убрать выбранные")) {
        removeSelectedRows();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::BeginDisabled(rows_.empty());
    if (ImGui::Button("Очистить список")) {
        clearRows();
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    const float rightButtonWidth = 128.0f;
    ImGui::SameLine();
    const float availW = ImGui::GetContentRegionAvail().x;
    if (availW > rightButtonWidth) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + availW - rightButtonWidth);
    }
    if (ImGui::Button("Ограничения", ImVec2(rightButtonWidth, 0.0f))) {
        openLimitationsModal_ = true;
    }
}

void WipeApp::renderTargetTable(float height) {
    constexpr ImGuiTableFlags kTableFlags =
        ImGuiTableFlags_Borders |
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_SizingStretchProp;

    if (ImGui::BeginTable("##TargetsTable", 5, kTableFlags, ImVec2(0.0f, height))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Путь", ImGuiTableColumnFlags_WidthStretch, 3.2f);
        ImGui::TableSetupColumn("Тип", ImGuiTableColumnFlags_WidthFixed, 82.0f);
        ImGui::TableSetupColumn("Размер", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("Статус", ImGuiTableColumnFlags_WidthFixed, 108.0f);
        ImGui::TableSetupColumn("Подробности", ImGuiTableColumnFlags_WidthStretch, 2.2f);
        ImGui::TableHeadersRow();

        if (rows_.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("Список пуст — выберите файлы/папки или перетащите их сюда (Drag & Drop)");
        } else {
            const bool busy = running_.load();
            for (std::size_t i = 0; i < rows_.size(); ++i) {
                auto& row = rows_[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();

                ImGui::TableNextColumn();
                const std::string selectableLabel = row.displayPath + "##row";
                if (ImGui::Selectable(selectableLabel.c_str(), row.selected,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                    if (!busy) {
                        if (!ImGui::GetIO().KeyCtrl) {
                            for (auto& other : rows_) {
                                other.selected = false;
                            }
                        }
                        row.selected = !row.selected;
                    }
                }
                if (ImGui::IsItemHovered() && !row.displayPath.empty()) {
                    ImGui::SetTooltip("%s", row.displayPath.c_str());
                }

                ImGui::TableNextColumn();
                const char* typeText = row.isSymlink ? "Симлинк" : (row.isDirectory ? "Каталог" : "Файл");
                ImGui::TextUnformatted(typeText);

                ImGui::TableNextColumn();
                if (row.isDirectory || row.isSymlink) {
                    ImGui::TextDisabled("—");
                } else {
                    const std::string sizeStr = formatBytes(row.sizeBytes);
                    ImGui::TextUnformatted(sizeStr.c_str());
                }

                ImGui::TableNextColumn();
                ImGui::TextColored(statusColor(row.status), "%s", statusText(row.status));

                ImGui::TableNextColumn();
                if (!row.details.empty()) {
                    ImGui::TextUnformatted(row.details.c_str());
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", row.details.c_str());
                    }
                }

                ImGui::PopID();
            }
        }

        ImGui::EndTable();
    }
}

void WipeApp::renderSettingsPanel() {
    ImGui::SeparatorText("Параметры затирания");
    const bool busy = running_.load();

    ImGui::BeginDisabled(busy);

    const float totalW = ImGui::GetContentRegionAvail().x;
    const float profileW = std::max(260.0f, totalW * 0.48f);
    const float blockW = std::max(140.0f, totalW * 0.20f);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Профиль:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(profileW);
    const std::string currentProfileStr = profileLabel(kProfiles[static_cast<std::size_t>(profileIndex_)]);
    if (ImGui::BeginCombo("##ProfileCombo", currentProfileStr.c_str())) {
        for (int i = 0; i < static_cast<int>(kProfiles.size()); ++i) {
            const std::string label = profileLabel(kProfiles[static_cast<std::size_t>(i)]);
            const bool isSelected = (profileIndex_ == i);
            if (ImGui::Selectable(label.c_str(), isSelected)) {
                profileIndex_ = i;
            }
            if (isSelected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine(0.0f, 18.0f);
    ImGui::TextUnformatted("Размер блока:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(blockW);
    if (ImGui::BeginCombo("##BlockSizeCombo", kBlockSizeLabels[static_cast<std::size_t>(blockSizeIndex_)])) {
        for (int i = 0; i < static_cast<int>(kBlockSizeLabels.size()); ++i) {
            const bool isSelected = (blockSizeIndex_ == i);
            if (ImGui::Selectable(kBlockSizeLabels[static_cast<std::size_t>(i)], isSelected)) {
                blockSizeIndex_ = i;
            }
            if (isSelected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }

    ImGui::Checkbox("Верификация после финального прохода (SHA-256)", &verifyFinalPass_);
    ImGui::SameLine(0.0f, 24.0f);
    ImGui::Checkbox("Dry-Run (тестовый прогон без изменения файлов)", &dryRun_);

    ImGui::EndDisabled();
}

void WipeApp::renderProgressPanel() {
    ImGui::SeparatorText("Ход выполнения");

    const bool busy = running_.load();
    const float actionColW = 190.0f;
    const float barW = std::max(200.0f, ImGui::GetContentRegionAvail().x - actionColW - 14.0f);

    ImGui::TextUnformatted(stageText_.c_str());

    char fileOverlay[64];
    std::snprintf(fileOverlay, sizeof(fileOverlay), "Текущий файл: %.1f%%", static_cast<double>(fileProgress_) * 100.0);
    ImGui::ProgressBar(fileProgress_, ImVec2(barW, 24.0f), fileOverlay);
    ImGui::SameLine(0.0f, 14.0f);

    ImGui::BeginDisabled(busy);
    if (!dryRun_) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.18f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.24f, 0.24f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.56f, 0.14f, 0.14f, 1.0f));
    }
    const char* startLabel = dryRun_ ? "Запустить Dry-Run" : "Начать затирание";
    if (ImGui::Button(startLabel, ImVec2(actionColW, 24.0f))) {
        handleStartClicked();
    }
    if (!dryRun_) {
        ImGui::PopStyleColor(3);
    }
    ImGui::EndDisabled();

    char overallOverlay[64];
    std::snprintf(overallOverlay, sizeof(overallOverlay), "Общий прогресс: %.1f%%", static_cast<double>(overallProgress_) * 100.0);
    ImGui::ProgressBar(overallProgress_, ImVec2(barW, 24.0f), overallOverlay);
    ImGui::SameLine(0.0f, 14.0f);

    ImGui::BeginDisabled(!busy || cancelRequested_);
    if (ImGui::Button("Отмена", ImVec2(actionColW, 24.0f))) {
        cancelRequested_ = true;
        stageText_ = "Отмена операции...";
        appendLog(LogLevel::Warning, "Запрошена остановка рабочего потока.");
        cancelWorker();
    }
    ImGui::EndDisabled();
}

void WipeApp::renderBottomTabs() {
    if (ImGui::BeginTabBar("##BottomTabs")) {
        if (ImGui::BeginTabItem("Журнал событий")) {
            const float footerH = ImGui::GetFrameHeightWithSpacing() + 4.0f;
            const float logH = std::max(70.0f, ImGui::GetContentRegionAvail().y - footerH);

            if (ImGui::BeginChild("##LogScroll", ImVec2(0.0f, logH), ImGuiChildFlags_Borders)) {
                for (const auto& entry : logs_) {
                    ImGui::TextColored(
                        logLevelColor(entry.level),
                        "[%s] [%s] %s",
                        entry.timestamp.c_str(),
                        logLevelTag(entry.level),
                        entry.text.c_str()
                    );
                }
                if (autoScrollLog_ && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 10.0f) {
                    ImGui::SetScrollHereY(1.0f);
                }
            }
            ImGui::EndChild();

            ImGui::Checkbox("Автопрокрутка", &autoScrollLog_);
            ImGui::SameLine();
            if (ImGui::Button("Очистить журнал")) {
                logs_.clear();
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Ограничения")) {
            if (ImGui::BeginChild("##LimitationsScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders)) {
                renderLimitationsContent();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
}

void WipeApp::renderLimitationsContent() {
    ImGui::TextWrapped(
        "Перезапись файла поверх существующего дескриптора не гарантирует физического уничтожения "
        "всех копий блоков на современных накопителях и файловых системах:"
    );
    ImGui::Spacing();

    ImGui::Bullet();
    ImGui::TextWrapped(
        "SSD и NVMe (wear-leveling и over-provisioning): контроллер флеш-памяти (FTL) транслирует "
        "логические адреса (LBA) в физические страницы. При перезаписи файла новые данные часто "
        "попадают в другие физические блоки, а прежнее содержимое может сохраняться в резервной "
        "области (over-provisioning) или переназначенных секторах до сборки мусора или команд "
        "уровня контроллера (ATA Secure Erase, NVMe Format / Sanitize). Для чувствительных данных "
        "на SSD надёжнее использовать полнодисковое шифрование с последующим уничтожением ключа."
    );
    ImGui::Spacing();

    ImGui::Bullet();
    ImGui::TextWrapped(
        "Copy-on-Write (CoW) файловые системы (Btrfs, ZFS, APFS): запись поверх существующего файла "
        "выделяет новые экстенты вместо перезаписи прежних блоков на месте. Старые блоки остаются на "
        "носителе до их повторного выделения или удаления связанных снапшотов."
    );
    ImGui::Spacing();

    ImGui::Bullet();
    ImGui::TextWrapped(
        "Снапшоты и теневые копии: снимки Btrfs/ZFS/LVM и теневые копии томов Windows (VSS) "
        "удерживают ссылки на историческое состояние файлов независимо от их перезаписи в активном дереве."
    );
    ImGui::Spacing();

    ImGui::Bullet();
    ImGui::TextWrapped(
        "Журналирование файловой системы: журналы метаданных и данных (например, ext4 data=journal "
        "или журнал NTFS) могут временно сохранять имена или фрагменты содержимого файлов до "
        "циклической перезаписи журнала."
    );
    ImGui::Spacing();

    ImGui::Bullet();
    ImGui::TextWrapped(
        "Внешние копии: жёсткие ссылки (hard links), клиенты облачной синхронизации, резервные копии, "
        "индексы поиска и файлы подкачки/гибернации не затрагиваются при затирании исходного файла."
    );
}

void WipeApp::renderModals() {
    if (openConfirmModal_) {
        ImGui::OpenPopup("Подтверждение безвозвратного удаления");
        openConfirmModal_ = false;
    }

    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(660.0f, 470.0f), ImGuiCond_Appearing);

    if (ImGui::BeginPopupModal("Подтверждение безвозвратного удаления", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.55f, 1.0f));
        if (pendingPlan_.hasRecursiveDirs) {
            ImGui::TextWrapped(
                "ВНИМАНИЕ: выбраны каталоги для рекурсивного удаления. Все перечисленные ниже файлы "
                "и вложенные каталоги будут перезаписаны и безвозвратно удалены минуя корзину."
            );
        } else {
            ImGui::TextWrapped(
                "ВНИМАНИЕ: выбранные файлы будут перезаписаны и безвозвратно удалены минуя корзину."
            );
        }
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();

        ImGui::Text("Файлов к обработке: %zu", pendingPlan_.files.size());
        ImGui::Text("Каталогов к удалению: %zu", pendingPlan_.directories.size());
        ImGui::Text("Общий объём: %s", formatBytes(pendingPlan_.totalBytes).c_str());
        ImGui::Text("Профиль: %s", profileLabel(pendingOptions_.profile).c_str());
        ImGui::Text("Размер блока: %s | Верификация: %s",
                    formatBytes(pendingOptions_.blockSize).c_str(),
                    pendingOptions_.verifyFinalPass ? "включена" : "отключена");
        if (!pendingPlan_.blockedPaths.empty()) {
            ImGui::TextColored(ImVec4(0.96f, 0.76f, 0.34f, 1.0f),
                               "Заблокировано защитой: %zu",
                               pendingPlan_.blockedPaths.size());
        }

        ImGui::Spacing();
        ImGui::TextUnformatted("Целевые объекты:");
        const float listH = std::max(120.0f, ImGui::GetContentRegionAvail().y - 78.0f);
        if (ImGui::BeginChild("##ConfirmTargetsList", ImVec2(0.0f, listH), ImGuiChildFlags_Borders)) {
            for (const auto& entry : pendingPlan_.files) {
                if (entry.isSymlink) {
                    ImGui::TextColored(ImVec4(0.95f, 0.73f, 0.30f, 1.0f),
                                       "[Симлинк, будет пропущен] %s",
                                       pathToUtf8(entry.path).c_str());
                } else {
                    ImGui::Text("[Файл] %s (%s)",
                                pathToUtf8(entry.path).c_str(),
                                formatBytes(entry.sizeBytes).c_str());
                }
            }
            for (const auto& dir : pendingPlan_.directories) {
                ImGui::TextColored(ImVec4(0.55f, 0.78f, 1.0f, 1.0f),
                                   "[Каталог] %s",
                                   pathToUtf8(dir).c_str());
            }
            for (const auto& blocked : pendingPlan_.blockedPaths) {
                ImGui::TextColored(ImVec4(0.96f, 0.42f, 0.42f, 1.0f),
                                   "[Заблокировано] %s",
                                   pathToUtf8(blocked).c_str());
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        const char* checkText = pendingPlan_.hasRecursiveDirs
            ? "Подтверждаю рекурсивное затирание выбранных каталогов и всего их содержимого"
            : "Подтверждаю безвозвратное затирание перечисленных файлов";
        ImGui::Checkbox(checkText, &confirmChecked_);

        ImGui::Spacing();
        ImGui::BeginDisabled(!confirmChecked_);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.18f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.24f, 0.24f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.56f, 0.14f, 0.14f, 1.0f));
        if (ImGui::Button("Затереть безвозвратно", ImVec2(200.0f, 0.0f))) {
            ScanResult plan = std::move(pendingPlan_);
            const WipeOptions opts = pendingOptions_;
            loadScanPlan(plan);
            fileProgress_ = 0.0f;
            overallProgress_ = 0.0f;
            stageText_ = "Запуск затирания...";
            appendLog(
                LogLevel::Info,
                "Старт операции (боевой режим, профиль: " + profileLabel(opts.profile) +
                    ", файлов: " + std::to_string(plan.files.size()) +
                    ", каталогов: " + std::to_string(plan.directories.size()) + ")"
            );
            startWorker(std::move(plan), opts);
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("Отмена", ImVec2(120.0f, 0.0f))) {
            appendLog(LogLevel::Info, "Затирание отменено на этапе подтверждения.");
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    if (openLimitationsModal_) {
        ImGui::OpenPopup("Ограничения безопасного затирания");
        openLimitationsModal_ = false;
    }

    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(640.0f, 420.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Ограничения безопасного затирания", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        const float bodyH = std::max(120.0f, ImGui::GetContentRegionAvail().y - 38.0f);
        if (ImGui::BeginChild("##LimModalBody", ImVec2(0.0f, bodyH), ImGuiChildFlags_None)) {
            renderLimitationsContent();
        }
        ImGui::EndChild();
        ImGui::Separator();
        if (ImGui::Button("Закрыть", ImVec2(120.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (openAlertModal_) {
        ImGui::OpenPopup("##AlertPopup");
        openAlertModal_ = false;
    }

    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##AlertPopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextUnformatted(alertTitle_.c_str());
        ImGui::Separator();
        ImGui::PushTextWrapPos(460.0f);
        ImGui::TextUnformatted(alertMessage_.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("ОК", ImVec2(110.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (openCloseConfirmModal_) {
        ImGui::OpenPopup("Операция не завершена");
        openCloseConfirmModal_ = false;
    }

    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Операция не завершена", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextUnformatted("Выполняется затирание файлов. Прервать операцию и закрыть приложение?");
        ImGui::Spacing();
        if (ImGui::Button("Прервать и выйти", ImVec2(160.0f, 0.0f))) {
            cancelWorker();
            exitApproved_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Продолжить работу", ImVec2(160.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

WipeOptions WipeApp::currentOptions() const {
    WipeOptions opts;
    opts.profile = kProfiles[static_cast<std::size_t>(profileIndex_)];
    opts.blockSize = kBlockSizes[static_cast<std::size_t>(blockSizeIndex_)];
    opts.verifyFinalPass = verifyFinalPass_;
    opts.dryRun = dryRun_;
    opts.allowProtectedPaths = false;
    return opts;
}

std::string WipeApp::makePathKey(const std::filesystem::path& p) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(p, ec);
    std::string utf8 = pathToUtf8((ec ? p : abs).lexically_normal());
#if defined(_WIN32)
    std::ranges::transform(utf8, utf8.begin(), [](unsigned char ch) {
        if (ch == '/') {
            return '\\';
        }
        return static_cast<char>(std::tolower(ch));
    });
#endif
    return utf8;
}

std::string WipeApp::formatBytes(std::uint64_t bytes) {
    char buf[64];
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = kKiB * 1024.0;
    constexpr double kGiB = kMiB * 1024.0;

    if (bytes < 1024U) {
        std::snprintf(buf, sizeof(buf), "%llu Б", static_cast<unsigned long long>(bytes));
    } else if (static_cast<double>(bytes) < kMiB) {
        std::snprintf(buf, sizeof(buf), "%.1f КиБ", static_cast<double>(bytes) / kKiB);
    } else if (static_cast<double>(bytes) < kGiB) {
        std::snprintf(buf, sizeof(buf), "%.2f МиБ", static_cast<double>(bytes) / kMiB);
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f ГиБ", static_cast<double>(bytes) / kGiB);
    }
    return buf;
}

const char* WipeApp::statusText(FileStatus status) {
    switch (status) {
    case FileStatus::Pending:
        return "Ожидает";
    case FileStatus::Wiping:
        return "Перезапись";
    case FileStatus::Deleted:
        return "Удалено";
    case FileStatus::Skipped:
        return "Пропущено";
    case FileStatus::Error:
        return "Ошибка";
    }
    return "";
}

std::string WipeApp::currentTimeString() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#if defined(_WIN32)
    ::localtime_s(&tmBuf, &tt);
#else
    ::localtime_r(&tt, &tmBuf);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
    return buf;
}

} // namespace swt::ui
