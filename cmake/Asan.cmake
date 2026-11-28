# Конфигурация Asan: Debug с AddressSanitizer MSVC в том же дереве сборки, что и Debug
# (cmake --build <дерево> --config Asan). Всё задаётся кэш-переменными: игры подключают движок
# через add_subdirectory, и обычная переменная этого каталога до их целей не дойдёт.
if(NOT MSVC OR NOT CMAKE_CONFIGURATION_TYPES)
    return()
endif()

if(NOT "Asan" IN_LIST CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_CONFIGURATION_TYPES "${CMAKE_CONFIGURATION_TYPES};Asan" CACHE STRING "" FORCE)
endif()

# /RTC несовместим с /fsanitize=address.
foreach(_asan_lang C CXX)
    string(REGEX REPLACE "/RTC(su|[1su])" "" _asan_flags "${CMAKE_${_asan_lang}_FLAGS_DEBUG}")
    set(CMAKE_${_asan_lang}_FLAGS_ASAN "${_asan_flags} /fsanitize=address" CACHE STRING "" FORCE)
endforeach()
foreach(_asan_kind EXE SHARED MODULE)
    set(CMAKE_${_asan_kind}_LINKER_FLAGS_ASAN "/debug /INCREMENTAL:NO" CACHE STRING "" FORCE)
endforeach()
set(CMAKE_STATIC_LINKER_FLAGS_ASAN "" CACHE STRING "" FORCE)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug,Asan>:Debug>DLL" CACHE STRING "" FORCE)
