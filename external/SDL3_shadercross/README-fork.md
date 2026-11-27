# Fork changes

This fork adds five small changes on top of upstream `1ff05bec`, one commit each. They exist so
that an engine can build shadercross from source inside its own CMake tree, compile SPIR-V for
a Vulkan version newer than 1.0, check the uniform buffer bindings of a shader, and see whether a
vertex shader declares its point size.

## SPIRV-Cross added by the parent project

`CMakeLists.txt` looked for SPIRV-Cross only under the target name that its package config
exports, `spirv_cross_c`. A parent project that adds SPIRV-Cross with `add_subdirectory` gets the
target `spirv-cross-c` instead, and shadercross then fell back to `find_package` and failed. Both
names are now accepted.

## `SDL_SHADERCROSS_PROP_SPIRV_TARGET_ENV_STRING`

Upstream calls DXC without `-fspv-target-env`, so every shader is compiled as SPIR-V 1.0 for
Vulkan 1.0. Wave intrinsics such as `WaveActiveCountBits` are then rejected with "Vulkan 1.1 is
required for Wave Operation".

The new property on the `props` of `SDL_ShaderCross_HLSL_Info` is passed to DXC as
`-fspv-target-env=<value>`, for example `vulkan1.2`. Without it the arguments are exactly
upstream's. It also affects the DXIL path: unless `SDL_SHADERCROSS_PROP_HLSL_SKIP_SPIRV_ROUNDTRIP_BOOLEAN`
is set, `SDL_ShaderCross_CompileDXILFromHLSL` goes through SPIR-V with the same `props`.

## `SDL_ShaderCross_GetDXCVersion`

```c
bool SDL_ShaderCross_GetDXCVersion(Uint32 *major, Uint32 *minor, Uint32 *commit_count);
```

Returns the version of the `dxcompiler` library that is actually loaded, via `IDxcVersionInfo2`.
`commit_count` tells apart releases that share `major.minor`: 1.9.2602 and 1.9.2607 both report
1.9. A caller that caches compiled shaders can put this version into the cache key, so that
switching DXC invalidates the cache.

The function is exported and listed in `SDL_shadercross.sym`.

## `uniform_buffer_binding_end` in the reflection metadata

`SDL_ShaderCross_ReflectGraphicsSPIRV` and `SDL_ShaderCross_ReflectComputeSPIRV` count only the
resources the shader actually reads. A uniform buffer that is declared but never read keeps its
binding in the SPIR-V (DXC gets `-fspv-preserve-bindings`) and drops out of the count, while the
buffers above it keep their bindings. SDL builds the resource layout for bindings 0..count-1, so a
read buffer above such a gap lies outside the layout.

The new field `uniform_buffer_binding_end` of `SDL_ShaderCross_GraphicsShaderMetadata` and
`SDL_ShaderCross_ComputePipelineMetadata` is one past the highest binding among the counted
uniform buffers. It equals `num_uniform_buffers` exactly when they occupy bindings 0..N-1. The
fields are appended at the end of the structs; nothing else changes.

## `declares_point_size` in the reflection metadata

A pipeline with a point topology needs its vertex shader to output `PointSize`; without it the
size of the points is undefined. The reflected outputs are only the ones with a location, so a
built-in output such as `PointSize` was not visible to the caller.

The new field `declares_point_size` of `SDL_ShaderCross_GraphicsShaderMetadata` is true when the
entry point declares a `PointSize` built-in output, as `[[vk::builtin("PointSize")]] float size :
PSIZE;` does in HLSL. It looks at the declaration, not at writes: it reads the full resource list
of the shader, while the other fields count the resources the shader actually uses. DXC drops a
`PointSize` output that is never written, so for HLSL compiled by DXC the field is true only when
the shader writes it. The field is appended at the end of the struct; nothing else changes.
