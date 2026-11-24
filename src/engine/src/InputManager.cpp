#include "PCH.h"
#include "InputManager.h"

InputManager::InputManager() = default;

void InputManager::HandleEvent(const SDL_Event& event)
{
    std::lock_guard<std::mutex> lock(input_mutex);
    switch (event.type)
    {
    case SDL_EVENT_MOUSE_MOTION:
        pending.mouse_x = event.motion.x;
        pending.mouse_y = event.motion.y;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (std::ranges::find(pending.held_keys, event.key.scancode) == pending.held_keys.end())
            pending.held_keys.push_back(event.key.scancode);
        pending.events.push_back({ event, event.key.mod });
        break;
    case SDL_EVENT_KEY_UP:
        std::erase(pending.held_keys, event.key.scancode);
        pending.events.push_back({ event, event.key.mod });
        break;
    case SDL_EVENT_TEXT_INPUT:
    {
        // event.text.text — временная память SDL: к чтению слепка в sim-потоке она уже освобождена.
        InputEvent& record = pending.events.emplace_back(InputEvent{ event, SDL_GetModState(), event.text.text });
        record.sdl.text.text = nullptr;
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        pending.mouse_buttons |= SDL_BUTTON_MASK(event.button.button);
        pending.events.push_back({ event, SDL_GetModState() });
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        pending.mouse_buttons &= ~SDL_BUTTON_MASK(event.button.button);
        pending.events.push_back({ event, SDL_GetModState() });
        break;
    case SDL_EVENT_MOUSE_WHEEL:
    {
        InputEvent& record = pending.events.emplace_back(InputEvent{ event, SDL_GetModState() });
        if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
            record.sdl.wheel.x         = -event.wheel.x;
            record.sdl.wheel.y         = -event.wheel.y;
            record.sdl.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
        }
        break;
    }
    default:
        break;
    }
}

void InputManager::StampSDL_Input()
{
    std::lock_guard<std::mutex> lock(input_mutex);
    snapshot = pending;
    pending.events.clear();
}

void InputManager::PushCommand(CommandId id, const void* data)
{
    std::lock_guard<std::mutex> lock(cmd_mutex_);
    commands_.push_back({ id, data });
}

void InputManager::ExecuteCommands(EngineContext* ctx)
{
    {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        commands_scratch_.swap(commands_);
        executing = true;
    }
    for (const InterfaceCommand& cmd : commands_scratch_) {
        const CommandFn& fn = registry_[static_cast<size_t>(cmd.id)];
        if (fn) fn(ctx, cmd.data);
    }
    commands_scratch_.clear();
    std::lock_guard<std::mutex> lock(cmd_mutex_);
    executing = false;
}

bool InputManager::HasPendingCommands()
{
    std::lock_guard<std::mutex> lock(cmd_mutex_);
    return executing || !commands_.empty();
}
