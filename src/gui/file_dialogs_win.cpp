#include "file_dialogs.hpp"

#include <windows.h>
#include <shobjidl.h>

#include <utility>

namespace swt::ui {

namespace {

class ComInitGuard {
public:
    ComInitGuard() noexcept {
        const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr)) {
            initialized_ = true;
            usable_ = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            usable_ = true;
        }
    }

    ~ComInitGuard() noexcept {
        if (initialized_) {
            ::CoUninitialize();
        }
    }

    ComInitGuard(const ComInitGuard&) = delete;
    ComInitGuard& operator=(const ComInitGuard&) = delete;

    [[nodiscard]] bool ok() const noexcept { return usable_; }

private:
    bool initialized_ = false;
    bool usable_ = false;
};

template <typename T>
class ComPtr {
public:
    ComPtr() noexcept = default;
    ~ComPtr() noexcept { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    void reset() noexcept {
        if (ptr_ != nullptr) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    [[nodiscard]] T** put() noexcept {
        reset();
        return &ptr_;
    }

    [[nodiscard]] T* get() const noexcept { return ptr_; }
    [[nodiscard]] T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

class CoTaskMemString {
public:
    CoTaskMemString() noexcept = default;
    ~CoTaskMemString() noexcept {
        if (ptr_ != nullptr) {
            ::CoTaskMemFree(ptr_);
        }
    }

    CoTaskMemString(const CoTaskMemString&) = delete;
    CoTaskMemString& operator=(const CoTaskMemString&) = delete;

    [[nodiscard]] PWSTR* put() noexcept { return &ptr_; }
    [[nodiscard]] PWSTR get() const noexcept { return ptr_; }

private:
    PWSTR ptr_ = nullptr;
};

} // namespace

DialogResult openFilesDialog(void* nativeParentHandle) {
    DialogResult out;
    ComInitGuard com;
    if (!com.ok()) {
        out.error = "Не удалось инициализировать COM для диалога выбора файлов";
        return out;
    }

    ComPtr<IFileOpenDialog> dialog;
    HRESULT hr = ::CoCreateInstance(
        CLSID_FileOpenDialog,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(dialog.put())
    );
    if (FAILED(hr)) {
        out.error = "Не удалось создать системный диалог выбора файлов";
        return out;
    }

    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NODEREFERENCELINKS);
    }
    dialog->SetTitle(L"Выберите файлы для затирания");

    hr = dialog->Show(static_cast<HWND>(nativeParentHandle));
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return out;
    }
    if (FAILED(hr)) {
        out.error = "Ошибка отображения диалога выбора файлов";
        return out;
    }

    ComPtr<IShellItemArray> items;
    hr = dialog->GetResults(items.put());
    if (FAILED(hr) || !items) {
        return out;
    }

    DWORD count = 0;
    if (FAILED(items->GetCount(&count))) {
        return out;
    }

    out.paths.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(items->GetItemAt(i, item.put())) && item) {
            CoTaskMemString pathStr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, pathStr.put())) && pathStr.get() != nullptr) {
                out.paths.emplace_back(pathStr.get());
            }
        }
    }
    return out;
}

std::optional<std::filesystem::path> openDirectoryDialog(std::string* errorOut, void* nativeParentHandle) {
    ComInitGuard com;
    if (!com.ok()) {
        if (errorOut != nullptr) {
            *errorOut = "Не удалось инициализировать COM для диалога выбора каталога";
        }
        return std::nullopt;
    }

    ComPtr<IFileOpenDialog> dialog;
    HRESULT hr = ::CoCreateInstance(
        CLSID_FileOpenDialog,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(dialog.put())
    );
    if (FAILED(hr)) {
        if (errorOut != nullptr) {
            *errorOut = "Не удалось создать системный диалог выбора каталога";
        }
        return std::nullopt;
    }

    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NODEREFERENCELINKS);
    }
    dialog->SetTitle(L"Выберите каталог для рекурсивного затирания");

    hr = dialog->Show(static_cast<HWND>(nativeParentHandle));
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return std::nullopt;
    }
    if (FAILED(hr)) {
        if (errorOut != nullptr) {
            *errorOut = "Ошибка отображения диалога выбора каталога";
        }
        return std::nullopt;
    }

    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(item.put())) || !item) {
        return std::nullopt;
    }

    CoTaskMemString pathStr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, pathStr.put())) && pathStr.get() != nullptr) {
        return std::filesystem::path(pathStr.get());
    }
    return std::nullopt;
}

} // namespace swt::ui
