#pragma once
#include <cstdlib>
#include <format>
#include <source_location>
#include <string_view>
#include <type_traits>
#include <utility>

namespace Log {
    enum class Level { Info, Warn, Error };

    // Место вызова едет внутри аргумента-формата: параметр по умолчанию нельзя поставить
    // после пакета аргументов, а здесь current() вычисляется в строке, где написан вызов.
    template <class... Args>
    struct FormatWithLocation {
        std::format_string<Args...> format;
        std::source_location location;

        template <class Text>
            requires std::convertible_to<const Text&, std::string_view>
        consteval FormatWithLocation(const Text& text, std::source_location at = std::source_location::current())
            : format(text), location(at) {}
    };

    void Write(Level level, const std::source_location& location, std::string_view message);

    template <class... Args>
    void Info(FormatWithLocation<std::type_identity_t<Args>...> format, Args&&... args) {
        Write(Level::Info, format.location, std::format(format.format, std::forward<Args>(args)...));
    }

    template <class... Args>
    void Warn(FormatWithLocation<std::type_identity_t<Args>...> format, Args&&... args) {
        Write(Level::Warn, format.location, std::format(format.format, std::forward<Args>(args)...));
    }

    template <class... Args>
    [[noreturn]] void Error(FormatWithLocation<std::type_identity_t<Args>...> format, Args&&... args) {
        Write(Level::Error, format.location, std::format(format.format, std::forward<Args>(args)...));
        std::abort();
    }
}
