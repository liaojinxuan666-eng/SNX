cmake_minimum_required(VERSION 3.16)
project(SNX LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(switch_nce_core STATIC
    core/src/nce_runtime.cpp
    core/src/nce_demo.cpp
    core/src/guest_thread.cpp
    core/src/vk_renderer.cpp
    core/src/vk/vk_device_caps.cpp
    core/src/vk/maxwell_to_vk.cpp
    core/src/vk/vk_staging_buffer_pool.cpp
    core/src/vk/vk_scheduler.cpp
    core/src/vk/vk_buffer_cache.cpp
    core/src/vk/vk_texture_cache.cpp
    core/src/vk/shader_recompiler_bridge.cpp
)

target_include_directories(switch_nce_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/core/include
)

target_compile_options(switch_nce_core PRIVATE -Wall -Wextra -Wpedantic)

enable_testing()
add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE switch_nce_core pthread)
add_test(NAME SNXMilestone3Tests COMMAND test_core)
