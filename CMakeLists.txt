cmake_minimum_required(VERSION 3.16)
project(SwitchNCE-KosmicKrisp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(SWITCH_NCE_WITH_VULKAN_HEADERS "Compile with real <vulkan/vulkan.h> for KosmicKrisp-iOS" OFF)
option(SWITCH_NCE_LINK_RUST_HLE "Link prebuilt libswitch_hle.a from rust/switch_hle" OFF)

add_library(switch_nce_hotpath STATIC
    cpp/nce_runtime.cpp
    cpp/vk13_kosmic_renderer.cpp
    cpp/vk/maxwell_to_vk.cpp
    cpp/vk/vk_staging_buffer_pool.cpp
    cpp/vk/vk_scheduler.cpp
)

target_include_directories(switch_nce_hotpath PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(switch_nce_hotpath PRIVATE -Wall -Wextra -Wpedantic)

if(SWITCH_NCE_WITH_VULKAN_HEADERS)
    target_compile_definitions(switch_nce_hotpath PUBLIC SWITCH_NCE_WITH_VULKAN_HEADERS=1)
endif()

if(APPLE)
    target_sources(switch_nce_hotpath PRIVATE ios/SwitchNCEKosmicHost.mm)
    target_compile_options(switch_nce_hotpath PRIVATE -fobjc-arc)
    find_library(QUARTZCORE_FRAMEWORK QuartzCore)
    find_library(FOUNDATION_FRAMEWORK Foundation)
    target_link_libraries(switch_nce_hotpath PUBLIC
        ${QUARTZCORE_FRAMEWORK}
        ${FOUNDATION_FRAMEWORK}
    )
endif()

if(SWITCH_NCE_LINK_RUST_HLE)
    target_link_libraries(switch_nce_hotpath PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/rust/switch_hle/target/aarch64-apple-ios/release/libswitch_hle.a
    )
endif()

enable_testing()
add_executable(test_hotpath tests/test_hotpath.cpp)
target_link_libraries(test_hotpath PRIVATE switch_nce_hotpath)
add_test(NAME SwitchNCEHotpathTests COMMAND test_hotpath)
