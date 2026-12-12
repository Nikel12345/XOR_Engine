#pragma once
#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "CommandId.h"

class EngineContext;

struct InputEvent {
    SDL_Event   sdl;
    SDL_Keymod  mods = SDL_KMOD_NONE;
    std::string text;
};

struct InputSnapshot {
    std::vector<InputEvent>   events;
    std::vector<SDL_Scancode> held_keys;
    SDL_MouseButtonFlags      mouse_buttons = 0;
    float                     mouse_x = 0.0f, mouse_y = 0.0f;
};

class InputManager {
public:
    InputManager();

    InputManager(const InputManager&) = delete;
    InputManager& operator=(const InputManager&) = delete;

    void HandleEvent(const SDL_Event& event);
    void StampSDL_Input();
    const InputSnapshot& GetSDL_Input() const { return snapshot; }

    void SetTextInputWanted(bool wanted) { text_input_wanted.store(wanted, std::memory_order_relaxed); }
    bool TextInputWanted() const { return text_input_wanted.load(std::memory_order_relaxed); }

    using CommandFn = std::function<void(EngineContext*, const void* data)>;

    void RegisterCommand(CommandId id, CommandFn fn) {
        registry_[static_cast<size_t>(id)] = std::move(fn);
    }
    bool HasCommand(CommandId id) const { return static_cast<bool>(registry_[static_cast<size_t>(id)]); }

    void PushCommand(CommandId id, const void* data = nullptr);

    void ExecuteCommands(EngineContext* ctx);
    bool HasPendingCommands();

private:
    struct InterfaceCommand {
        CommandId   id;
        const void* data;
    };

    std::mutex        input_mutex;
    InputSnapshot     pending;
    InputSnapshot     snapshot;
    std::atomic<bool> text_input_wanted{ false };

    std::mutex                    cmd_mutex_;
    std::vector<InterfaceCommand> commands_;
    std::vector<InterfaceCommand> commands_scratch_;
    bool                          executing = false;
    std::array<CommandFn, static_cast<size_t>(CommandId::COUNT)> registry_{};
};
