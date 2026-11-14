#pragma once
#include <functional>
#include <string>
#include "Aliases.h"

using UIClickFunc = std::function<void(const UIVarKey& instance)>;

struct UIClick {
    std::string id;
    UIVarKey    instance;
};
