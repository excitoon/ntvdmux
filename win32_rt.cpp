#include <win32_rt.h>
#include <string.h>

#ifdef _MSC_VER
#pragma function(memset, memcpy)
#endif

// Volatile stores prevent the compiler from lowering these loops to calls to themselves.
extern "C" void * __cdecl memset(void * dst, int value, size_t count)
{
    auto * bytes = static_cast<volatile uint8_t *>(dst);
    for (size_t i = 0; i < count; ++i)
    {
        bytes[i] = static_cast<uint8_t>(value);
    }
    return dst;
}

extern "C" void * __cdecl memcpy(void * dst, const void * src, size_t count)
{
    auto * out = static_cast<volatile uint8_t *>(dst);
    const auto * in = static_cast<const uint8_t *>(src);
    for (size_t i = 0; i < count; ++i)
    {
        out[i] = in[i];
    }
    return dst;
}

MappedFile::~MappedFile()
{
    Close();
}

bool MappedFile::Open(const wchar_t * path)
{
    Close();
    if (!path || !*path)
    {
        return Fail(ERROR_INVALID_NAME);
    }

    file_.Reset(CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file_)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED)
        {
            const DWORD attributes = GetFileAttributesW(path);
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                return Fail(ERROR_DIRECTORY);
            }
        }
        return Fail(error);
    }
    if (GetFileType(file_.Get()) != FILE_TYPE_DISK)
    {
        return Fail(ERROR_INVALID_NAME);
    }

    LARGE_INTEGER length;
    if (!GetFileSizeEx(file_.Get(), &length))
    {
        return Fail(GetLastError());
    }
    if (length.QuadPart < 0 || static_cast<uint64_t>(length.QuadPart) > SIZE_MAX)
    {
        return Fail(ERROR_FILE_TOO_LARGE);
    }
    if (length.QuadPart == 0)
    {
        return true;
    }

    mapping_.Reset(CreateFileMappingW(file_.Get(), nullptr, PAGE_READONLY, 0, 0, nullptr));
    if (!mapping_)
    {
        return Fail(GetLastError());
    }
    view = static_cast<const uint8_t *>(MapViewOfFile(mapping_.Get(), FILE_MAP_READ, 0, 0, 0));
    if (!view)
    {
        return Fail(GetLastError());
    }
    size = static_cast<size_t>(length.QuadPart);
    return true;
}

void MappedFile::Close()
{
    if (view)
    {
        UnmapViewOfFile(view);
        view = nullptr;
    }
    size = 0;
    mapping_.Reset();
    file_.Reset();
}

bool MappedFile::Fail(DWORD error)
{
    Close();
    SetLastError(error);
    return false;
}

namespace
{

constexpr DWORD kWideChunk = 256;

bool WriteBytes(HANDLE handle, const char * data, DWORD size)
{
    while (size)
    {
        DWORD written = 0;
        if (!WriteFile(handle, data, size, &written, nullptr) || !written)
        {
            return false;
        }
        size -= written;
        data += written;
    }
    return true;
}

} // namespace

void WriteError(const wchar_t * text)
{
    const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    if (!text || !handle || handle == INVALID_HANDLE_VALUE)
    {
        return;
    }

    DWORD mode;
    const bool is_console = GetConsoleMode(handle, &mode) != 0;
    while (*text)
    {
        DWORD count = 0;
        while (count < kWideChunk && text[count])
        {
            ++count;
        }
        if (count == kWideChunk && IS_HIGH_SURROGATE(text[count - 1]) && IS_LOW_SURROGATE(text[count]))
        {
            --count;
        }

        if (is_console)
        {
            DWORD written = 0;
            if (!WriteConsoleW(handle, text, count, &written, nullptr) || !written)
            {
                return;
            }
            text += written;
            continue;
        }

        char bytes[kWideChunk * 4];
        const int length = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(count), bytes,
            static_cast<int>(sizeof(bytes)), nullptr, nullptr);
        if (!length || !WriteBytes(handle, bytes, static_cast<DWORD>(length)))
        {
            return;
        }
        text += count;
    }
}
