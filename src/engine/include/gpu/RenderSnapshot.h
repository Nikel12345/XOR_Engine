#pragma once
#include <cstdint>
#include <vector>

namespace RenderSnap {

    struct ShadowCam {
        float   max_range = 0.0f;
        uint8_t is_ortho = 0;
    };

    struct LightCams {
        std::vector<ShadowCam> cams;
        // Число ИСТОЧНИКОВ, а не камер.
        uint32_t num_lights = 0;
    };

}
