cmake_minimum_required(VERSION 3.21)

project(SecureWipeTool
    VERSION 1.0.0
    DESCRIPTION "Cross-platform secure file wiping utility"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SWT_BUILD_GUI "Build the desktop GUI application (Dear ImGui + GLFW + OpenGL3)" ON)
option(SWT_BUILD_TESTS "Build unit and integration tests for swcore" ON)
option(SWT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer for swcore and tests" OFF)
option(SWT_STATIC_RUNTIME "Link C/C++ runtime statically on Windows for a standalone executable" ON)

if(WIN32 AND SWT_STATIC_RUNTIME AND NOT SWT_ENABLE_SANITIZERS)
    if(MSVC)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()

include(FetchContent)

function(swt_apply_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wnon-virtual-dtor
            -Wold-style-cast
            -Wcast-align
            -Woverloaded-virtual
            -Wconversion
            -Wsign-conversion
        )
    endif()
endfunction()

function(swt_apply_sanitizers target_name)
    if(NOT SWT_ENABLE_SANITIZERS)
        return()
    endif()

    if(MSVC)
        target_compile_options(${target_name} PRIVATE /fsanitize=address)
        target_compile_definitions(${target_name} PRIVATE
            _DISABLE_STRING_ANNOTATION
            _DISABLE_VECTOR_ANNOTATION
        )
        target_link_options(${target_name} PRIVATE /INCREMENTAL:NO)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        if(MINGW)
            message(WARNING "ASan/UBSan support on MinGW toolchains is limited; passing sanitizer flags anyway.")
        endif()
        target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
    endif()
endfunction()

set(SWCORE_SOURCES
    src/core/csprng.cpp
    src/core/path_guard.cpp
    src/core/secure_buffer.cpp
    src/core/sha256.cpp
    src/core/wipe_engine.cpp
)

if(WIN32)
    list(APPEND SWCORE_SOURCES src/core/platform_win.cpp)
elseif(UNIX)
    list(APPEND SWCORE_SOURCES src/core/platform_linux.cpp)
else()
    message(FATAL_ERROR "Unsupported target platform")
endif()

add_library(swcore STATIC ${SWCORE_SOURCES})

target_include_directories(swcore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

if(WIN32)
    target_compile_definitions(swcore PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
    target_link_libraries(swcore PRIVATE bcrypt)
endif()

swt_apply_warnings(swcore)
swt_apply_sanitizers(swcore)

if(SWT_BUILD_GUI)
    find_package(OpenGL REQUIRED)

    find_package(glfw3 3.3 QUIET)
    if(NOT glfw3_FOUND)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            glfw
            GIT_REPOSITORY https://github.com/glfw/glfw.git
            GIT_TAG 3.4
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(glfw)
    endif()

    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG v1.91.5
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(imgui)

    add_library(imgui_gl3 STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    )
    target_include_directories(imgui_gl3 SYSTEM PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_link_libraries(imgui_gl3 PUBLIC glfw OpenGL::GL)
    target_compile_definitions(imgui_gl3 PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS)

    set(SWT_GUI_SOURCES
        src/gui/app.hpp
        src/gui/app.cpp
        src/gui/file_dialogs.hpp
        src/gui/main.cpp
    )
    if(WIN32)
        list(APPEND SWT_GUI_SOURCES src/gui/file_dialogs_win.cpp)
    elseif(UNIX)
        list(APPEND SWT_GUI_SOURCES src/gui/file_dialogs_linux.cpp)
    endif()

    add_executable(secure-wipe-tool ${SWT_GUI_SOURCES})

    target_link_libraries(secure-wipe-tool PRIVATE
        swcore
        imgui_gl3
    )

    if(WIN32)
        target_compile_definitions(secure-wipe-tool PRIVATE
            UNICODE
            _UNICODE
            WIN32_LEAN_AND_MEAN
            NOMINMAX
        )
        target_link_libraries(secure-wipe-tool PRIVATE ole32 shell32 uuid)
        set_target_properties(secure-wipe-tool PROPERTIES WIN32_EXECUTABLE TRUE)
        if(MSVC)
            target_link_options(secure-wipe-tool PRIVATE /ENTRY:mainCRTStartup)
        elseif(MINGW AND SWT_STATIC_RUNTIME)
            target_link_options(secure-wipe-tool PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
    endif()

    swt_apply_warnings(secure-wipe-tool)
endif()

if(SWT_BUILD_TESTS)
    include(CTest)
    enable_testing()

    find_package(Catch2 3 QUIET)
    if(NOT Catch2_FOUND)
        FetchContent_Declare(
            Catch2
            GIT_REPOSITORY https://github.com/catchorg/Catch2.git
            GIT_TAG v3.7.1
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(Catch2)
    endif()

    add_executable(swcore_tests
        tests/test_csprng.cpp
        tests/test_path_guard.cpp
        tests/test_secure_buffer.cpp
        tests/test_sha256.cpp
        tests/test_wipe_engine.cpp
    )

    target_link_libraries(swcore_tests PRIVATE
        swcore
        Catch2::Catch2WithMain
    )

    swt_apply_warnings(swcore_tests)
    swt_apply_sanitizers(swcore_tests)

    include(Catch OPTIONAL)
    if(COMMAND catch_discover_tests)
        catch_discover_tests(swcore_tests)
    else()
        add_test(NAME swcore_tests COMMAND swcore_tests)
    endif()
endif()
