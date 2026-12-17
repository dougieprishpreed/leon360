# glslang for leon360's console build: GLSL to SPIR-V on the console, for the GX shaders the renderer writes as the
# game asks for them (vulkan4xenon then compiles the SPIR-V with xost and keeps it). As glslang-xenon's xsdk/ builds
# it: no SPIRV-Tools optimiser (glslang runs it only for HLSL or size optimisation), no HLSL front end.
cmake_minimum_required(VERSION 3.22.1)
project(leon360_glslang CXX)

set(GLSLANG_SOURCE "" CACHE PATH "glslang-xenon's checkout")
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory("${GLSLANG_SOURCE}" glslang)
