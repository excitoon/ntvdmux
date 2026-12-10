#pragma once

#include <stddef.h>

// The returned argument tail points into command_line.
bool ParseCommandLine(const wchar_t * command_line, wchar_t * target, size_t capacity, const wchar_t *& args);

// The executable must be absolute, with quotes around any spaces. The template points into command_line.
bool ParseExecutableCommand(const wchar_t * command_line, wchar_t * executable, size_t capacity,
    const wchar_t *& arg_template);

bool BuildCommandLine(const wchar_t * exe, const wchar_t * arg_template, const wchar_t * target,
    const wchar_t * args, wchar_t * output, size_t capacity);

bool IsAbsolutePath(const wchar_t * path);
