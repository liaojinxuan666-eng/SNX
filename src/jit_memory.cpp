#include "switch_nce/jit_memory.hpp"

#include <cstring>
#include <utility>

#if defined(__APPLE__)
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/vm_map.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace switch_nce {

DualMappedJitRegion::~DualMappedJitRegion() {
    Release();
}

DualMappedJitRegion::DualMappedJitRegion(DualMappedJitRegion&& other) noexcept
    : rw_base_(std::exchange(other.rw_base_, nullptr)),
      rx_base_(std::exchange(other.rx_base_, nullptr)),
      size_(std::exchange(other.size_, 0)),
      dual_mapped_(std::exchange(other.dual_mapped_, false)) {}

DualMappedJitRegion& DualMappedJitRegion::operator=(DualMappedJitRegion&& other) noexcept {
    if (this != &other) {
        Release();
        rw_base_ = std::exchange(other.rw_base_, nullptr);
        rx_base_ = std::exchange(other.rx_base_, nullptr);
        size_ = std::exchange(other.size_, 0);
        dual_mapped_ = std::exchange(other.dual_mapped_, false);
    }
    return *this;
}

bool DualMappedJitRegion::Allocate(std::size_t requested_bytes, std::string* error_out) {
    Release();
    const std::size_t aligned = AlignUp(requested_bytes, kIosPageSize);
    if (aligned == 0) {
        if (error_out) *error_out = "Requested JIT region size is zero";
        return false;
    }

#if defined(__APPLE__)
    vm_address_t rx_addr = 0;
    kern_return_t kr = vm_allocate(mach_task_self(), &rx_addr, aligned, VM_FLAGS_ANYWHERE);
    if (kr != KERN_SUCCESS) {
        if (error_out) *error_out = "vm_allocate failed for RX region";
        return false;
    }

    // Set RX alias to VM_PROT_READ | VM_PROT_EXECUTE (requires JIT / CS_DEBUGGED on iOS)
    kr = vm_protect(mach_task_self(), rx_addr, aligned, FALSE, VM_PROT_READ | VM_PROT_EXECUTE);
    if (kr != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rx_addr, aligned);
        if (error_out) *error_out = "vm_protect RX failed (ensure JIT / CS_DEBUGGED is active)";
        return false;
    }

    // Create RW alias pointing to the exact same physical pages via vm_remap
    vm_address_t rw_addr = 0;
    vm_prot_t cur_prot = 0;
    vm_prot_t max_prot = 0;
    kr = vm_remap(
        mach_task_self(),
        &rw_addr,
        aligned,
        0,
        VM_FLAGS_ANYWHERE | VM_FLAGS_RETURN_DATA_ADDR,
        mach_task_self(),
        rx_addr,
        FALSE,
        &cur_prot,
        &max_prot,
        VM_INHERIT_DEFAULT);

    if (kr != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rx_addr, aligned);
        if (error_out) *error_out = "vm_remap failed for RW alias";
        return false;
    }

    kr = vm_protect(mach_task_self(), rw_addr, aligned, FALSE, VM_PROT_READ | VM_PROT_WRITE);
    if (kr != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), rw_addr, aligned);
        vm_deallocate(mach_task_self(), rx_addr, aligned);
        if (error_out) *error_out = "vm_protect RW failed";
        return false;
    }

    rw_base_ = reinterpret_cast<u8*>(rw_addr);
    rx_base_ = reinterpret_cast<const u8*>(rx_addr);
    size_ = aligned;
    dual_mapped_ = true;
    return true;
#else
    void* ptr = mmap(nullptr, aligned, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ptr == MAP_FAILED) {
        // Fallback to RW-only mapping when host restricts W^X (sufficient for static rewrite tests)
        ptr = mmap(nullptr, aligned, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    }
    if (ptr == MAP_FAILED) {
        if (error_out) *error_out = "mmap failed for JIT region";
        return false;
    }
    rw_base_ = static_cast<u8*>(ptr);
    rx_base_ = static_cast<const u8*>(ptr);
    size_ = aligned;
    dual_mapped_ = false;
    return true;
#endif
}

void DualMappedJitRegion::Release() {
    if (!IsValid()) return;
#if defined(__APPLE__)
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(rw_base_), size_);
    if (dual_mapped_) {
        vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(rx_base_), size_);
    }
#else
    munmap(rw_base_, size_);
#endif
    rw_base_ = nullptr;
    rx_base_ = nullptr;
    size_ = 0;
    dual_mapped_ = false;
}

void DualMappedJitRegion::FlushInstructionCache(std::size_t offset, std::size_t size) const {
    if (!IsValid() || offset + size > size_) return;
#if defined(__APPLE__)
    sys_icache_invalidate(const_cast<u8*>(rx_base_ + offset), size);
#elif defined(__GNUC__) || defined(__clang__)
    char* begin = reinterpret_cast<char*>(const_cast<u8*>(rx_base_ + offset));
    __builtin___clear_cache(begin, begin + size);
#endif
}

} // namespace switch_nce
