#include "file_dialogs.hpp"

#include <cerrno>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace swt::ui {

namespace {

struct ExecOutput {
    bool launched = false;
    int exitCode = -1;
    std::string stdoutText;
};

ExecOutput runProcess(const std::vector<std::string>& args) {
    ExecOutput result;
    if (args.empty()) {
        return result;
    }

    int pipeFd[2] = {-1, -1};
    if (::pipe(pipeFd) != 0) {
        return result;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipeFd[0]);
        ::close(pipeFd[1]);
        return result;
    }

    if (pid == 0) {
        ::close(pipeFd[0]);
        ::dup2(pipeFd[1], STDOUT_FILENO);
        ::close(pipeFd[1]);

        std::vector<char*> argv;
        argv.reserve(args.size() + 1U);
        for (const auto& a : args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);

        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }

    ::close(pipeFd[1]);
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(pipeFd[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        result.stdoutText.append(buf, static_cast<std::size_t>(n));
    }
    ::close(pipeFd[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}

    if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
        result.launched = (result.exitCode != 127);
    }
    return result;
}

std::vector<std::filesystem::path> splitLines(const std::string& text) {
    std::vector<std::filesystem::path> paths;
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (!line.empty()) {
            paths.emplace_back(line);
        }
    }
    return paths;
}

} // namespace

DialogResult openFilesDialog(void* /*nativeParentHandle*/) {
    DialogResult out;

    const auto zenity = runProcess({
        "zenity", "--file-selection", "--multiple", "--separator=\n",
        "--title=Выберите файлы для затирания"
    });
    if (zenity.launched) {
        if (zenity.exitCode == 0) {
            out.paths = splitLines(zenity.stdoutText);
        }
        return out;
    }

    const auto kdialog = runProcess({
        "kdialog", "--getopenfilename", "--multiple", "--separate-output",
        "--title", "Выберите файлы для затирания"
    });
    if (kdialog.launched) {
        if (kdialog.exitCode == 0) {
            out.paths = splitLines(kdialog.stdoutText);
        }
        return out;
    }

    out.error = "Системный диалог недоступен (установите zenity или kdialog, либо используйте drag-and-drop)";
    return out;
}

std::optional<std::filesystem::path> openDirectoryDialog(std::string* errorOut, void* /*nativeParentHandle*/) {
    const auto zenity = runProcess({
        "zenity", "--file-selection", "--directory",
        "--title=Выберите каталог для рекурсивного затирания"
    });
    if (zenity.launched) {
        if (zenity.exitCode == 0) {
            const auto lines = splitLines(zenity.stdoutText);
            if (!lines.empty()) {
                return lines.front();
            }
        }
        return std::nullopt;
    }

    const auto kdialog = runProcess({
        "kdialog", "--getexistingdirectory",
        "--title", "Выберите каталог для рекурсивного затирания"
    });
    if (kdialog.launched) {
        if (kdialog.exitCode == 0) {
            const auto lines = splitLines(kdialog.stdoutText);
            if (!lines.empty()) {
                return lines.front();
            }
        }
        return std::nullopt;
    }

    if (errorOut != nullptr) {
        *errorOut = "Системный диалог недоступен (установите zenity или kdialog, либо используйте drag-and-drop)";
    }
    return std::nullopt;
}

} // namespace swt::ui
