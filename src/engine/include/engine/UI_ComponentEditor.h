#pragma once
#include "ComponentSerializer.h"
#include "ParamsSpec.h"

class EngineContext;

namespace ui {
    // Черновик (kNoEntity) UI-поток правит напрямую: он вне дерева батчей. У живой энтити
    // правки, меняющие состав батчей, обязаны идти командой в sim.
    struct EditTarget {
        EngineContext* ctx    = nullptr;
        Entity         entity = kNoEntity;

        bool live() const { return entity != kNoEntity; }
    };

    void DrawEntityComponents(const EditTarget& target, Archetype& arch, size_t row);

    // true — поле изменено в этом кадре. После прямой записи after_edit уже вызван; у полей,
    // ушедших командой, его вызовет хендлер.
    bool DrawComponentFields(const EditTarget& target, const ComponentSpec& spec,
                             Archetype& arch, size_t row);

    bool WriteFields(const EditTarget& target, const ComponentSpec& spec, Archetype& arch, size_t row,
                     size_t first, const double* values, size_t count);

    const ComponentSpec* GizmoTarget(const Archetype& arch, size_t& first);

    bool DrawParamsFields(const ParamsSpec& spec, std::vector<uint8_t>& blob);
}
