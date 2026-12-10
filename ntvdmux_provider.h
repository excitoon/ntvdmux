#pragma once
#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define NTVDMUX_ABI_VERSION 1

typedef struct _NTVDMUX_PROBE_CTX
{
    uint32_t        abi_version;
    uint32_t        struct_size;
    const wchar_t * target_path;
    const uint8_t * file_view;
    size_t          file_size;

    wchar_t         override_exe[MAX_PATH];
    wchar_t         override_args[1024];
    wchar_t         match_reason[256];
} NTVDMUX_PROBE_CTX;

typedef int32_t (__stdcall * PFN_NTVDMUX_PROBE)(NTVDMUX_PROBE_CTX * ctx);
typedef uint32_t (__stdcall * PFN_NTVDMUX_RUN)(
    const wchar_t * target_path,
    const wchar_t * effective_args,
    const wchar_t * working_dir
);

#ifdef __cplusplus
}
#endif
