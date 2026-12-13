cmake_minimum_required(VERSION 3.16)
project(SwitchNCE-iOS LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(switch_nce_core STATIC
    src/jit_memory.cpp
    src/nso_loader.cpp
    src/arm64_rewriter.cpp
    src/hle_kernel.cpp
    src/nvdrv_frontend.cpp
    src/vk13_metal_bridge.cpp
)

target_include_directories(switch_nce_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(switch_nce_core PRIVATE
    -Wall -Wextra -Wpedantic
)

if(APPLE)
    target_sources(switch_nce_core PRIVATE ios/SwitchNCEBridge.mm)
    target_compile_options(switch_nce_core PRIVATE -fobjc-arc)
    find_library(METAL_FRAMEWORK Metal)
    find_library(QUARTZCORE_FRAMEWORK QuartzCore)
    find_library(FOUNDATION_FRAMEWORK Foundation)
    target_link_libraries(switch_nce_core PUBLIC
        ${METAL_FRAMEWORK}
        ${QUARTZCORE_FRAMEWORK}
        ${FOUNDATION_FRAMEWORK}
    )
endif()

enable_testing()
add_executable(test_switch_nce tests/test_switch_nce.cpp)
target_link_libraries(test_switch_nce PRIVATE switch_nce_core)
add_test(NAME SwitchNCEUnitTests COMMAND test_switch_nce)
