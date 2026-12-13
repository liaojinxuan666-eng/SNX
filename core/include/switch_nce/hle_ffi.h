#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HleKernel HleKernel;

typedef struct GpfifoEntryFfi {
    uint64_t gpu_va;
    uint32_t word_count;
    uint32_t _pad;
} GpfifoEntryFfi;

typedef struct NsoLayoutFfi {
    size_t text_offset;
    size_t text_size;
    size_t ro_offset;
    size_t ro_size;
    size_t data_offset;
    size_t data_size;
    size_t bss_size;
    size_t image_span;
} NsoLayoutFfi;

typedef int32_t (*GpuSubmitCallback)(void* user_data, const GpfifoEntryFfi* entries, size_t count);

HleKernel* switch_hle_create(void);
void       switch_hle_destroy(HleKernel* kernel);
uint8_t*   switch_hle_tls_ptr(HleKernel* kernel);
void       switch_hle_set_gpu_submit_cb(HleKernel* kernel, GpuSubmitCallback cb, void* user_data);
void       switch_hle_set_hid_buttons(HleKernel* kernel, uint64_t buttons_mask);
void       switch_hle_dispatch_svc(HleKernel* kernel, uint16_t svc_id, uint64_t* regs_x0_x7);

int32_t switch_hle_probe_nso_span(const uint8_t* file_data, size_t file_size, NsoLayoutFfi* out_layout);
int32_t switch_hle_load_nso_into(const uint8_t* file_data, size_t file_size, uint8_t* dst_rw, size_t dst_size);

#ifdef __cplusplus
}
#endif
