#pragma once

#include <stdint.h>

struct MappedFile;

uint32_t RunProviders(const wchar_t * target_path, const wchar_t * arguments, const wchar_t * working_dir,
    MappedFile & file);
