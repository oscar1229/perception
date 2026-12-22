// SPDX-License-Identifier: GPL-3.0-or-later
// Shared SDL initialization, SSH desktop selection and window events.
#include "video/display.hpp"

#include <SDL.h>
#include <iostream>
#include <stdexcept>
#include <string>
#ifdef __linux__
#include <cstdlib>
#include <cstring>
#include <filesystem>  // NOLINT(build/c++17) Required for SSH Wayland discovery.
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace eis {
namespace {

#ifdef __linux__
// SSH can inherit SDL's Wayland driver selection without the desktop socket name.
void select_local_wayland_display() {
    const char *driver = std::getenv("SDL_VIDEODRIVER");
    if (!std::getenv("SSH_CONNECTION") || std::getenv("WAYLAND_DISPLAY") || std::getenv("WAYLAND_SOCKET") ||
        (driver && std::strcmp(driver, "wayland") != 0) || (!driver && std::getenv("DISPLAY")))
        return;

    const char *runtime = std::getenv("XDG_RUNTIME_DIR");
    const auto uid = geteuid();
    const std::string directory = runtime && *runtime ? runtime : "/run/user/" + std::to_string(uid);
    struct stat info {};
    if (lstat(directory.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != uid)
        return;

    std::string display;
    std::error_code error;
    std::filesystem::directory_iterator entry(directory, error), end;
    for (; !error && entry != end; entry.increment(error)) {
        const auto name = entry->path().filename().string();
        if (name.compare(0, 8, "wayland-") != 0 || name.size() == 8 ||
            name.find_first_not_of("0123456789", 8) != std::string::npos)
            continue;
        if (lstat(entry->path().c_str(), &info) != 0 || !S_ISSOCK(info.st_mode) || info.st_uid != uid)
            continue;
        if (!display.empty())
            throw std::runtime_error("Multiple Wayland displays found. Set WAYLAND_DISPLAY to select one.");
        display = name;
    }
    if (error || display.empty())
        return;

    if ((!runtime || !*runtime) && SDL_setenv("XDG_RUNTIME_DIR", directory.c_str(), 1) != 0)
        throw std::runtime_error("Cannot set XDG_RUNTIME_DIR for Wayland");
    if (SDL_setenv("WAYLAND_DISPLAY", display.c_str(), 0) != 0)
        throw std::runtime_error("Cannot set WAYLAND_DISPLAY");
    std::cerr << "SSH preview: using " << directory << '/' << display << '\n';
}
#endif

} // namespace

VideoSubsystem::VideoSubsystem() {
#ifdef __linux__
    select_local_wayland_display();
#endif
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
        throw std::runtime_error(std::string("SDL video: ") + SDL_GetError());
}

VideoSubsystem::~VideoSubsystem() {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

bool VideoSubsystem::poll_events(bool *resized) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT ||
            (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE) ||
            (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE))
            open_ = false;
        if (resized && event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
            *resized = true;
    }
    return open_;
}

} // namespace eis
