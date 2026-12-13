#include "switch_nce/vk/shader_recompiler_bridge.hpp"

#include <cstring>
#include <fstream>

namespace switch_nce::vk {

namespace {

constexpr u64 kDiskCacheMagic = 0x0031304353584E53ULL; // "SNXSC01\0"

// Minimal valid SPIR-V 1.5 module header stub (magic, version 1.5, generator, bound=1, schema=0)
// Used until Eden/Yuzu `shader_recompiler` is linked via SWITCH_NCE_WITH_EDEN_SHADER_RECOMPILER.
std::vector<u32> EmitFallbackSpirvStub() {
    return {
        0x07230203u, // SPIR-V magic
        0x00010500u, // SPIR-V 1.5 (Vulkan 1.3)
        0x00000000u, // Generator
        0x00000001u, // Bound
        0x00000000u, // Schema
    };
}

} // namespace

u64 MaxwellShaderCache::HashSass(const u8* sass_bytes, std::size_t size) {
    u64 h = 14695981039346656037ULL;
    if (!sass_bytes) return h;
    for (std::size_t i = 0; i < size; ++i) {
        h ^= sass_bytes[i];
        h *= 1099511628211ULL;
    }
    return h;
}

const CompiledSpirvShader& MaxwellShaderCache::TranslateOrLookup(
    ShaderStage stage,
    const u8* sass_bytes,
    std::size_t sass_size) {
    const u64 key = HashSass(sass_bytes, sass_size) ^ (static_cast<u64>(stage) << 60);
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        return it->second;
    }

    CompiledSpirvShader out{};
    out.maxwell_hash = key;
    out.stage = stage;
    out.from_disk_cache = false;

#if defined(SWITCH_NCE_WITH_EDEN_SHADER_RECOMPILER)
    // Hook point: invoke Shader::Translator::TranslateProgram() -> EmitSPIRV()
    out.spirv_words = EmitFallbackSpirvStub();
#else
    out.spirv_words = EmitFallbackSpirvStub();
#endif

    auto [inserted, _] = cache_.emplace(key, std::move(out));
    return inserted->second;
}

bool MaxwellShaderCache::SaveToDisk(const std::string& path) const {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    const u64 magic = kDiskCacheMagic;
    const u32 count = static_cast<u32>(cache_.size());
    ofs.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    ofs.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (const auto& [hash, shader] : cache_) {
        const u32 stage = static_cast<u32>(shader.stage);
        const u32 words = static_cast<u32>(shader.spirv_words.size());
        ofs.write(reinterpret_cast<const char*>(&hash), sizeof(hash));
        ofs.write(reinterpret_cast<const char*>(&stage), sizeof(stage));
        ofs.write(reinterpret_cast<const char*>(&words), sizeof(words));
        if (words > 0) {
            ofs.write(reinterpret_cast<const char*>(shader.spirv_words.data()),
                      static_cast<std::streamsize>(words * sizeof(u32)));
        }
    }
    return ofs.good();
}

bool MaxwellShaderCache::LoadFromDisk(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;

    u64 magic = 0;
    u32 count = 0;
    ifs.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    ifs.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!ifs || magic != kDiskCacheMagic) return false;

    for (u32 i = 0; i < count; ++i) {
        u64 hash = 0;
        u32 stage = 0;
        u32 words = 0;
        ifs.read(reinterpret_cast<char*>(&hash), sizeof(hash));
        ifs.read(reinterpret_cast<char*>(&stage), sizeof(stage));
        ifs.read(reinterpret_cast<char*>(&words), sizeof(words));
        if (!ifs || words > (4 * 1024 * 1024)) return false;

        CompiledSpirvShader shader{};
        shader.maxwell_hash = hash;
        shader.stage = static_cast<ShaderStage>(stage);
        shader.from_disk_cache = true;
        shader.spirv_words.resize(words);
        if (words > 0) {
            ifs.read(reinterpret_cast<char*>(shader.spirv_words.data()),
                     static_cast<std::streamsize>(words * sizeof(u32)));
        }
        cache_[hash] = std::move(shader);
    }
    return true;
}

} // namespace switch_nce::vk
