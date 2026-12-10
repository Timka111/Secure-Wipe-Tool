#include "app.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include <filesystem>
#include <string>
#include <vector>

namespace {

void configureTheme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0f;
    style.FrameRounding = 4.0f;
    style.PopupRounding = 5.0f;
    style.TabRounding = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.FramePadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.CellPadding = ImVec2(8.0f, 5.0f);

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.12f, 0.14f, 1.0f);
    c[ImGuiCol_ChildBg] = ImVec4(0.09f, 0.10f, 0.12f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.13f, 0.14f, 0.17f, 0.98f);
    c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.19f, 0.23f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.22f, 0.25f, 0.30f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 0.30f, 0.36f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.21f, 0.25f, 0.31f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.34f, 0.42f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.18f, 0.22f, 0.28f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.22f, 0.32f, 0.46f, 0.65f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.38f, 0.54f, 0.80f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.28f, 0.42f, 0.60f, 1.0f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.18f, 0.21f, 1.0f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.10f, 0.11f, 0.13f, 1.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(0.12f, 0.13f, 0.16f, 1.0f);
    c[ImGuiCol_PlotHistogram] = ImVec4(0.24f, 0.54f, 0.86f, 1.0f);
    c[ImGuiCol_Tab] = ImVec4(0.16f, 0.18f, 0.22f, 1.0f);
    c[ImGuiCol_TabHovered] = ImVec4(0.26f, 0.36f, 0.49f, 0.90f);
    c[ImGuiCol_TabSelected] = ImVec4(0.22f, 0.32f, 0.45f, 1.0f);
}

void loadSystemCyrillicFont(ImGuiIO& io) {
    static ImVector<ImWchar> glyphRanges;
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    builder.AddText("—–×•№…");
    builder.BuildRanges(&glyphRanges);

#if defined(_WIN32)
    const std::vector<const char*> candidates = {
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\tahoma.ttf"
    };
#else
    const std::vector<const char*> candidates = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf"
    };
#endif

    for (const char* fontPath : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(fontPath, ec)) {
            if (io.Fonts->AddFontFromFileTTF(fontPath, 17.5f, nullptr, glyphRanges.Data) != nullptr) {
                return;
            }
        }
    }

    io.Fonts->AddFontDefault();
}

void dropCallback(GLFWwindow* window, int count, const char** paths) {
    auto* app = static_cast<swt::ui::WipeApp*>(glfwGetWindowUserPointer(window));
    if (app == nullptr || count <= 0 || paths == nullptr) {
        return;
    }

    std::vector<std::filesystem::path> dropped;
    dropped.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        if (paths[i] != nullptr) {
            const auto* u8 = reinterpret_cast<const char8_t*>(paths[i]);
            dropped.emplace_back(std::u8string(u8));
        }
    }
    app->onDropPaths(dropped);
}

void windowCloseCallback(GLFWwindow* window) {
    auto* app = static_cast<swt::ui::WipeApp*>(glfwGetWindowUserPointer(window));
    if (app != nullptr && !app->requestClose()) {
        glfwSetWindowShouldClose(window, GLFW_FALSE);
    }
}

} // namespace

int main(int /*argc*/, char* /*argv*/[]) {
    if (glfwInit() == GLFW_FALSE) {
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

    GLFWwindow* window = glfwCreateWindow(1040, 740, "Secure Wipe Tool", nullptr, nullptr);
    if (window == nullptr) {
        glfwTerminate();
        return 1;
    }

    glfwSetWindowSizeLimits(window, 760, 560, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    configureTheme();
    loadSystemCyrillicFont(io);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    void* nativeHandle = nullptr;
#if defined(_WIN32)
    nativeHandle = static_cast<void*>(glfwGetWin32Window(window));
#endif

    swt::ui::WipeApp app([]() { glfwPostEmptyEvent(); }, nativeHandle);
    glfwSetWindowUserPointer(window, &app);
    glfwSetDropCallback(window, dropCallback);
    glfwSetWindowCloseCallback(window, windowCloseCallback);

    while (glfwWindowShouldClose(window) == GLFW_FALSE && !app.shouldExit()) {
        glfwWaitEventsTimeout(0.05);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        app.renderFrame();

        ImGui::Render();
        int fbW = 0;
        int fbH = 0;
        glfwGetFramebufferSize(window, &fbW, &fbH);
        glViewport(0, 0, fbW, fbH);
        glClearColor(0.11f, 0.12f, 0.14f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
