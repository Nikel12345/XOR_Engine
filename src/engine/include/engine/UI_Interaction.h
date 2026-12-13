#pragma once
#include <functional>
#include <string>
#include "UI_Index.h"

using UIClickFunc = std::function<void(const UIVarKey& instance)>;

struct UIClick {
    std::string id;
    UIVarKey    instance;
};
