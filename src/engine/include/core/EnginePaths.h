#pragma once
#include <string>
#include <string_view>

std::string EnginePath(std::string_view rel);
// Данные, которые пишет движок: сцены (saved_scene/) и config/. Корень — рабочий каталог игры.
std::string UserPath(std::string_view rel);
