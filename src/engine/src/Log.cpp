#include "Log.h"
#include "Utils.h"
#include <cstdio>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {
    struct Console {
        bool colors = false;
#ifdef _WIN32
        HANDLE handle = nullptr;
#endif
    };

    Console OpenConsole() {
        Console console;
#ifdef _WIN32
        HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
        DWORD mode = 0;
        if (handle == INVALID_HANDLE_VALUE || !GetConsoleMode(handle, &mode)) return console;
        console.handle = handle;
        console.colors = SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
        console.colors = isatty(fileno(stderr)) != 0;
#endif
        return console;
    }

    void Print(const Console& console, std::string_view line) {
#ifdef _WIN32
        // Через fwrite консоль читает UTF-8 в своей OEM-кодировке: кириллица в сообщении выйдет мусором.
        if (console.handle) {
            int length = safe_size_i(line.size());
            int wide_length = MultiByteToWideChar(CP_UTF8, 0, line.data(), length, nullptr, 0);
            std::wstring wide(safe_i_u32(wide_length), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, line.data(), length, wide.data(), wide_length);
            DWORD written = 0;
            WriteConsoleW(console.handle, wide.data(), safe_i_u32(wide_length), &written, nullptr);
            return;
        }
#endif
        std::fwrite(line.data(), 1, line.size(), stderr);
    }
}

void Log::Write(Level level, const std::source_location& location, std::string_view message) {
    static const Console console = OpenConsole();

    std::string_view label;
    std::string_view color;
    switch (level) {
    case Level::Info:  label = "INFO "; break;
    case Level::Warn:  label = "WARN "; color = "\x1b[33m"; break;
    case Level::Error: label = "ERROR"; color = "\x1b[31m"; break;
    }
    if (!console.colors) color = {};
    std::string_view reset = color.empty() ? "" : "\x1b[0m";

    std::string_view path = location.file_name();
    std::string_view file = path.substr(path.find_last_of("/\\") + 1);

    Print(console, std::format("{}{}  {}:{}  {}{}\n", color, label, file, location.line(), message, reset));
}
