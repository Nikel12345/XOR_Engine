# ============================================================
#  Внешние под-библиотеки
# ============================================================

# yyjson — вендорный JSON (манифесты ресурсов сцены: Engine::Save/LoadScene). C-либа из одного
# .c/.h (external/yyjson, MIT). Линкуется только Engine (PRIVATE): json — деталь файлового IO,
# наружу торчат лишь Save/LoadScene(папка).
add_library(yyjson STATIC
    "${XOR_Engine_SOURCE_DIR}/external/yyjson/yyjson.c"
)
target_include_directories(yyjson PUBLIC
    "${XOR_Engine_SOURCE_DIR}/external/yyjson"
)

# Yoga — flex-раскладка UI (Meta, MIT). Компилируем исходники напрямую (external/yoga/yoga/*.cpp),
# include-корень external/yoga (#include <yoga/...>). Требует C++20. Линкует только Engine (PRIVATE):
# Yoga-типы прячет UI_Manager (заголовок форвардит opaque-типы), в игру не течёт — как SDL_ttf в FontManager.
file(GLOB_RECURSE YOGA_SRC CONFIGURE_DEPENDS "${XOR_Engine_SOURCE_DIR}/external/yoga/yoga/*.cpp")
add_library(yoga STATIC ${YOGA_SRC})
target_include_directories(yoga PUBLIC "${XOR_Engine_SOURCE_DIR}/external/yoga")
target_compile_features(yoga PUBLIC cxx_std_20)

# ============================================================
#  EngineCore — словарь и утилиты, не знающие ни про ECS, ни про GPU.
#  Сюда попадает только то, что переживёт замену ЛЮБОЙ из целей выше.
# ============================================================
add_library(EngineCore STATIC)
target_compile_features(EngineCore PUBLIC cxx_std_23)

# ENGINE_PROFILE: кадровый профайлер (Prof::/PROF_SCOPE). ON (дев) — замеры активны;
# OFF (шиппинг) — FrameProfiler::Add/Frame пустеют inline, PROF_SCOPE исчезает, вся
# стоимость (мьютекс/хэш/строки/печать) уходит. PUBLIC: Prof:: зовут все три яруса и игра.
option(ENGINE_PROFILE "Кадровый профайлер (Prof::/PROF_SCOPE)" ON)
target_compile_definitions(EngineCore PUBLIC ENGINE_PROFILE=$<BOOL:${ENGINE_PROFILE}>)

target_compile_definitions(EngineCore PRIVATE XOR_ENGINE_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

set(ENGINECORE_SRC
    src/Utils.cpp
    src/EngineProfiler.cpp
    src/EnginePaths.cpp
    src/Log.cpp
)
set(ENGINECORE_HDR
    include/core/Aliases.h
    include/core/ResourceId.h
    include/core/ResourceRegistry.h
    include/core/ResourceTags.h
    include/core/CommandId.h
    include/core/Utils.h
    include/core/config.h
    include/core/EngineProfiler.h
    include/core/EnginePaths.h
    include/core/Log.h
    include/core/PCH.h
)
list(TRANSFORM ENGINECORE_SRC PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINECORE_HDR PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
target_sources(EngineCore PRIVATE ${ENGINECORE_SRC} ${ENGINECORE_HDR})
source_group("Source"  FILES ${ENGINECORE_SRC})
source_group("Headers" FILES ${ENGINECORE_HDR})

# glm PUBLIC: его раскрывает общий PCH.h, который лежит здесь же.
target_include_directories(EngineCore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include/core
    "${XOR_Engine_SOURCE_DIR}/external/glm"
)
target_link_libraries(EngineCore PUBLIC
    SDL3::SDL3          # Utils.h/config.h/PCH.h включают SDL; цель даёт и include-пути
)
target_precompile_headers(EngineCore PRIVATE [["PCH.h"]])

# ============================================================
#  EngineEcs — ECS-ядро: ObjectManager + компоненты + сцены.
#  Лист: не зависит ни от рендера, ни от GPU. Линкуется и Engine, и Physics.
# ============================================================
add_library(EngineEcs STATIC)
target_compile_features(EngineEcs PUBLIC cxx_std_23)

set(ENGINEECS_SRC
    src/ObjectManager.cpp
    src/BaseComponents.cpp
    src/ComponentSerializer.cpp
)
set(ENGINEECS_HDR
    include/ecs/ObjectManager.h
    include/ecs/ObjectManager.inl
    include/ecs/BaseComponents.h
    include/ecs/ComponentStorage.h
    include/ecs/SceneData.h
    include/ecs/ComponentSerializer.h
)
list(TRANSFORM ENGINEECS_SRC PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINEECS_HDR PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
target_sources(EngineEcs PRIVATE ${ENGINEECS_SRC} ${ENGINEECS_HDR})
source_group("Source"  FILES ${ENGINEECS_SRC})
source_group("Headers" FILES ${ENGINEECS_HDR})

target_include_directories(EngineEcs PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include/ecs
)
target_link_libraries(EngineEcs PUBLIC
    EngineCore                                              # словарь и утилиты + общий PCH
    SDL3::SDL3                                              # BaseComponents.h включает SDL; цель даёт и include-пути
    Sheaf                                                   # scene.sheaf: ComponentSerializer.h раскрывает sheaf-типы
)
target_precompile_headers(EngineEcs PRIVATE [["PCH.h"]])

# ============================================================
#  EngineGpu — GPU-кор: буферы, шейдеры, текстуры, пассы.
#  НЕ зависит от рендера/модели/материалов/ECS/ImGui/SDL_image.
#  Это та либа, которую будет линковать модуль физики.
# ============================================================
add_library(EngineGpu STATIC)
target_compile_features(EngineGpu PUBLIC cxx_std_23)

set(ENGINEGPU_SRC
    src/QueueManager.cpp
    src/TransferManager.cpp
    src/BufferManager.cpp
    src/BufferManager_Binds.cpp
    src/BufferManager_Update.cpp
    src/BufferManager_Utils.cpp
    src/ShaderManager.cpp
    src/ShaderManager_ShadersCreate.cpp
    src/ShaderManager_SPVLoad.cpp
    src/TextureManager.cpp
    src/PreviewPacker.cpp
    src/PassManager.cpp
    src/PipeManager.cpp
    src/GeometryPool.cpp
    src/RenderCommandData.cpp
    src/GpuContext.cpp
    src/SparseRankChannel.cpp
    src/CpuUploadBuffer.cpp
)
set(ENGINEGPU_HDR
    include/gpu/GpuQueues.h
    include/gpu/QueueManager.h
    include/gpu/TransferManager.h
    include/gpu/BufferManager.h
    include/gpu/BufferData.h
    include/gpu/BufferUpdateStruct.h
    include/gpu/ShaderManager.h
    include/gpu/ShaderData.h
    include/gpu/ShaderTypes.h
    include/gpu/TextureManager.h
    include/gpu/TextureData.h
    include/gpu/PreviewPacker.h
    include/gpu/PassManager.h
    include/gpu/PipeManager.h
    include/gpu/GeometryPool.h
    include/gpu/RenderCommandData.h
    include/gpu/RenderSnapshot.h
    include/gpu/BatchData.h
    include/gpu/GpuContext.h
    include/gpu/SparseRankChannel.h
    include/gpu/RangeAllocator.h
    include/gpu/CpuUploadBuffer.h
)
list(TRANSFORM ENGINEGPU_SRC PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINEGPU_HDR PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
# .h добавляем в target_sources, чтобы они отображались в Solution Explorer (не компилируются).
target_sources(EngineGpu PRIVATE ${ENGINEGPU_SRC} ${ENGINEGPU_HDR})
source_group("Source"  FILES ${ENGINEGPU_SRC})
source_group("Headers" FILES ${ENGINEGPU_HDR})

# Заголовки разложены по ярусам (include/{core,ecs,gpu,engine}), и каждая цель отдаёт наружу
# ТОЛЬКО свой: нижние приходят по линковке. Поэтому включение вверх не резолвится — границу
# слоёв держит компилятор, а не договорённость.
# SDL3 и glm экспонируются PUBLIC, т.к. публичные заголовки GPU-кора их включают
# (раньше SDL3-инклуд протекал к игре случайно через ImGui — теперь явно отсюда).
target_include_directories(EngineGpu PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include/gpu
    "${XOR_Engine_SOURCE_DIR}/external/SDL3_shadercross/include"   # ShaderManager.h раскрывает SDL_ShaderCross_*
)
target_include_directories(EngineGpu PRIVATE
    "${XOR_Engine_SOURCE_DIR}/external/rectpack2D"                 # TextureManager: упаковка атласа
)

target_link_libraries(EngineGpu PUBLIC
    EngineCore          # словарь и утилиты + общий PCH
    SDL3::SDL3          # SDL3-инклуды публичных заголовков GPU-кора приходят вместе с целью
)
target_link_libraries(EngineGpu PRIVATE
    SDL3_shadercross::SDL3_shadercross-static   # компиляция шейдеров — только внутри
)

target_precompile_headers(EngineGpu PRIVATE [["PCH.h"]])

# ============================================================
#  Engine — рендер/оркестрация: пассы, data-модули, ECS, UI, цикл.
#  Линкует EngineGpu (PUBLIC) и добавляет всё остальное.
# ============================================================
add_library(Engine STATIC)
target_compile_features(Engine PUBLIC cxx_std_23)

# A/B-стенд префасса (Engine_PrepassBench.cpp) — компилируется как пустой TU, пока
# ENGINE_BENCH=OFF. Включить сравнение: cmake -DENGINE_BENCH=ON. Тело стенда под
# #if ENGINE_BENCH, боевой Engine.cpp его не тянет.
option(ENGINE_BENCH "Собирать A/B-стенд замеров префасса" OFF)

set(ENGINE_MANAGERS_SRC
    src/CameraManager.cpp
    src/MaterialManager.cpp
    src/ModelManager.cpp
    src/ThreadController.cpp
    src/SlotController.cpp
    src/InputManager.cpp
    src/FontManager.cpp
)
set(ENGINE_MANAGERS_HDR
    include/engine/CameraManager.h
    include/engine/MaterialManager.h
    include/engine/ModelManager.h
    include/engine/ThreadController.h
    include/engine/SlotController.h
    include/engine/InputManager.h
    include/engine/InputCommands.h
    include/engine/TextureLoader.h
    include/engine/FontManager.h
)
set(ENGINE_STRUCTS_SRC
    src/CameraStruct.cpp
    src/ParamsSpec.cpp
)
set(ENGINE_STRUCTS_HDR
    include/engine/CameraStruct.h
    include/engine/MaterialData.h
    include/engine/MaterialParams.h
    include/engine/ParamsSpec.h
    include/engine/ModelData.h
    include/engine/PositionStructure.h
    include/engine/LightStruct.h
)
set(ENGINE_DATAMODULES_SRC
    src/CullingDataModule.cpp
    src/TextureStateDataModule.cpp
    src/IndirectDataModule.cpp
    src/LightDataModule.cpp
    src/PIB_DataModule.cpp
    src/TransformDataModule.cpp
    src/InstanceDataModule.cpp
    src/UI_DataModule.cpp
    src/UI_ClipDataModule.cpp
    src/TransformRows.cpp
)
set(ENGINE_DATAMODULES_HDR
    include/engine/CullingDataModule.h
    include/engine/TextureStateDataModule.h
    include/engine/IndirectDataModule.h
    include/engine/LightDataModule.h
    include/engine/PIB_DataModule.h
    include/engine/TransformDataModule.h
    include/engine/InstanceDataModule.h
    include/engine/UI_DataModule.h
    include/engine/UI_ClipDataModule.h
    include/engine/TransformRows.h
)
set(ENGINE_SYSTEMS_SRC
    src/LightSystem.cpp
    src/TransformHierarchySystem.cpp
)
set(ENGINE_SYSTEMS_HDR
    include/engine/LightSystem.h
    include/engine/TransformHierarchySystem.h
)
set(ENGINE_PRESETS_HDR
    include/engine/TextureSamplerPresets.h
    include/engine/TexturesPresets.h
)
set(ENGINE_UTILS_SRC
    src/BatchBuilder.cpp
    src/DrawPopulation.cpp
    src/FPSCounter.cpp
)
set(ENGINE_UTILS_HDR
    include/engine/BatchBuilder.h
    include/engine/DrawPopulation.h
    include/engine/FPSCounter.h
)
set(ENGINE_CORE_SRC
    src/Engine.cpp
    src/Engine_Frame.cpp
    src/Engine_Scene.cpp
    src/Engine_PrepassBench.cpp
    src/DefaultRenderPassSet.cpp
    src/DefaultShaderSet.cpp
    src/DefaultResourceSet.cpp
    src/DefaultUpdateSet.cpp
    src/DefaultCommandSet.cpp
    src/UI_ImGui.cpp
    src/UI_Widgets.cpp
    src/UI_Hierarchy.cpp
    src/UI_AssetBrowser.cpp
    src/UI_Inspector.cpp
    src/UI_ComponentEditor.cpp
    src/EngineContext.cpp
    src/TextureLoader.cpp
    src/UI_Manager.cpp
    src/UI_Manager_Build.cpp
    src/UI_Manager_Emit.cpp
    src/UI_Manager_Input.cpp
    src/UI_Markup.cpp
    src/UI_Style.cpp
    src/UI_Text.cpp
    src/UI_Document.cpp
)
set(ENGINE_CORE_HDR
    include/engine/Engine.h
    include/engine/DefaultRenderPassSet.h
    include/engine/DefaultShaderSet.h
    include/engine/DefaultResourceSet.h
    include/engine/DefaultUpdateSet.h
    include/engine/DefaultCommandSet.h
    include/engine/UI_ImGui.h
    include/engine/UI_Internal.h
    include/engine/UI_Widgets.h
    include/engine/UI_ComponentEditor.h
    include/engine/PCH_Engine.h
    include/engine/EngineContext.h
    include/engine/UI_Manager.h
    include/engine/UI_Index.h
    include/engine/UI_Style.h
    include/engine/UI_Text.h
    include/engine/UI_Node.h
    include/engine/UI_Document.h
    include/engine/UI_Interaction.h
    include/engine/UI_Markup.h
)

# Абсолютим всё одинаково — иначе source_group не совпадёт с target_sources.
list(TRANSFORM ENGINE_MANAGERS_SRC    PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_MANAGERS_HDR    PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_STRUCTS_SRC     PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_STRUCTS_HDR     PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_DATAMODULES_SRC PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_DATAMODULES_HDR PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_SYSTEMS_SRC     PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_SYSTEMS_HDR     PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_PRESETS_HDR     PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_UTILS_SRC       PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_UTILS_HDR       PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_CORE_SRC        PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)
list(TRANSFORM ENGINE_CORE_HDR        PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/)

target_sources(Engine PRIVATE
    ${ENGINE_MANAGERS_SRC}    ${ENGINE_MANAGERS_HDR}
    ${ENGINE_STRUCTS_SRC}     ${ENGINE_STRUCTS_HDR}
    ${ENGINE_DATAMODULES_SRC} ${ENGINE_DATAMODULES_HDR}
    ${ENGINE_SYSTEMS_SRC}     ${ENGINE_SYSTEMS_HDR}
    ${ENGINE_PRESETS_HDR}
    ${ENGINE_UTILS_SRC}       ${ENGINE_UTILS_HDR}
    ${ENGINE_CORE_SRC}        ${ENGINE_CORE_HDR}
)

source_group("Source/Managers"     FILES ${ENGINE_MANAGERS_SRC})
source_group("Source/Structs"      FILES ${ENGINE_STRUCTS_SRC})
source_group("Source/DataModules"  FILES ${ENGINE_DATAMODULES_SRC})
source_group("Source/Systems"      FILES ${ENGINE_SYSTEMS_SRC})
source_group("Source/Utils"        FILES ${ENGINE_UTILS_SRC})
source_group("Source/Core"         FILES ${ENGINE_CORE_SRC})
source_group("Headers/Managers"    FILES ${ENGINE_MANAGERS_HDR})
source_group("Headers/Structs"     FILES ${ENGINE_STRUCTS_HDR})
source_group("Headers/DataModules" FILES ${ENGINE_DATAMODULES_HDR})
source_group("Headers/Systems"     FILES ${ENGINE_SYSTEMS_HDR})
source_group("Headers/Presets"     FILES ${ENGINE_PRESETS_HDR})
source_group("Headers/Utils"       FILES ${ENGINE_UTILS_HDR})
source_group("Headers/Core"        FILES ${ENGINE_CORE_HDR})

target_include_directories(Engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include/engine
)
target_include_directories(Engine PRIVATE
    "${XOR_Engine_SOURCE_DIR}/external/SDL3_image/include"   # только TextureLoader.cpp
    "${XOR_Engine_SOURCE_DIR}/external/SDL3_ttf/include"     # только FontManager.cpp (растеризация глифов)
    "${XOR_Engine_SOURCE_DIR}/external/yoga"                 # только UI_Manager*.cpp и UI_Style.cpp (#include <yoga/...>)
    "${XOR_Engine_SOURCE_DIR}/external/SDL3/src/video/khronos"  # только Engine.cpp (VkPhysicalDeviceFeatures для SDL_GPUVulkanOptions)
)

# Свой PCH: PCH.h + imgui.h (8 из 38 TU зовут ImGui). Отдельный он не ради скорости, а по
# необходимости — общий PCH с imgui не собрался бы в EngineCore/Ecs/Gpu: ImGui линкуется сюда
# PRIVATE, и ниже его include-путей просто нет.
target_precompile_headers(Engine PRIVATE [["PCH_Engine.h"]])

target_link_libraries(Engine PUBLIC
    EngineGpu
    EngineEcs
)
target_link_libraries(Engine PRIVATE
    ImGui                                                            # только UI_*.cpp/Engine.cpp; игра ходит через фасад UI_ImGui

    "${XOR_Engine_SOURCE_DIR}/external/SDL3_image/lib/x64/SDL3_image.lib"  # только TextureLoader
    "${XOR_Engine_SOURCE_DIR}/external/SDL3_ttf/lib/x64/SDL3_ttf.lib"      # только FontManager (SDL_ttf)
    yyjson                                                            # манифесты ресурсов сцены (Save/LoadScene)
    yoga                                                              # только UI_Manager (flex-раскладка; заголовок форвардит типы)
)

target_compile_definitions(Engine PRIVATE
    $<$<BOOL:${ENGINE_BENCH}>:ENGINE_BENCH=1>   # тело Engine_PrepassBench.cpp
)

# C4062 (switch по enum без default пропускает значение) — ошибка: новое значение enum не соберётся,
# пока его не впишут в каждый такой switch. Поэтому в switch по перечням видов default не пишут.
foreach(engine_target EngineCore EngineEcs EngineGpu Engine)
    target_compile_options(${engine_target} PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/we4062>")
endforeach()
