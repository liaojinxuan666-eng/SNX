#pragma once

#include "switch_nce/nce_runtime.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace switch_nce::vk {

enum class ShaderStage : u32 {
    Vertex   = 0,
    Fragment = 1,
    Compute  = 2,
};

struct CompiledSpirvShader {
    u64 maxwell_hash = 0;
    ShaderStage stage = ShaderStage::Vertex;
    std::vector<u32> spirv_words;
    bool from_disk_cache = false;
};

// Bridge between Switch Maxwell SASS shader binaries and Vulkan 1.3 SPIR-V (for KosmicKrisp NIR->MSL).
// Supports:
//   1. FNV-1a 64-bit hashing of Maxwell SASS bytecode
//   2. Persistent on-disk binary cache ("SNXSC01") to eliminate iPhone shader-compile stutter
//   3. Pluggable external recompiler hook (ready for Eden/Yuzu GPLv3 `shader_recompiler`)
class MaxwellShaderCache {
public:
    static u64 HashSass(const u8* sass_bytes, std::size_t size);

    // Translates Maxwell SASS -> SPIR-V (or returns cached SPIR-V from memory/disk).
    const CompiledSpirvShader& TranslateOrLookup(
        ShaderStage stage,
        const u8* sass_bytes,
        std::size_t sass_size);

    // Save/load compiled SPIR-V cache to/from disk (Documents/ShaderCache/<title_id>.snxsc).
    bool SaveToDisk(const std::string& path) const;
    bool LoadFromDisk(const std::string& path);

    std::size_t CachedCount() const noexcept { return cache_.size(); }

private:
    std::unordered_map<u64, CompiledSpirvShader> cache_;
};

} // namespace switch_nce::vk
