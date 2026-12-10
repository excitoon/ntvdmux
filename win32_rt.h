#pragma once

#include <windows.h>
#include <stdint.h>
#include <stddef.h>

inline constexpr size_t kCommandLineCapacity = 32767;

template <typename T>
class HeapBuffer
{
  public:
    HeapBuffer() = default;

    explicit HeapBuffer(size_t count)
    {
        Allocate(count);
    }

    ~HeapBuffer()
    {
        Release();
    }

    HeapBuffer(const HeapBuffer &) = delete;
    HeapBuffer & operator=(const HeapBuffer &) = delete;

    HeapBuffer(HeapBuffer && other) noexcept : data_(other.data_)
    {
        other.data_ = nullptr;
    }

    HeapBuffer & operator=(HeapBuffer && other) noexcept
    {
        if (this != &other)
        {
            Release();
            data_ = other.data_;
            other.data_ = nullptr;
        }
        return *this;
    }

    bool Allocate(size_t count)
    {
        if (count > SIZE_MAX / sizeof(T))
        {
            return false;
        }
        if (!count)
        {
            Release();
            return true;
        }
        auto * data = static_cast<T *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(T)));
        if (!data)
        {
            return false;
        }
        Release();
        data_ = data;
        return true;
    }

    T * Get() const
    {
        return data_;
    }

    explicit operator bool() const
    {
        return data_ != nullptr;
    }

  private:
    void Release()
    {
        if (data_)
        {
            HeapFree(GetProcessHeap(), 0, data_);
            data_ = nullptr;
        }
    }

    T * data_ = nullptr;
};

class UniqueHandle
{
  public:
    UniqueHandle() = default;

    explicit UniqueHandle(HANDLE handle) : handle_(handle)
    {
    }

    ~UniqueHandle()
    {
        Reset();
    }

    UniqueHandle(const UniqueHandle &) = delete;
    UniqueHandle & operator=(const UniqueHandle &) = delete;

    HANDLE Get() const
    {
        return handle_;
    }

    explicit operator bool() const
    {
        return handle_ && handle_ != INVALID_HANDLE_VALUE;
    }

    void Reset(HANDLE handle = nullptr)
    {
        if (handle_ == handle)
        {
            return;
        }
        if (*this)
        {
            CloseHandle(handle_);
        }
        handle_ = handle;
    }

  private:
    HANDLE handle_ = nullptr;
};

struct MappedFile
{
    const uint8_t * view = nullptr;
    size_t size = 0;

    ~MappedFile();

    bool Open(const wchar_t * path);
    void Close();

  private:
    bool Fail(DWORD error);

    UniqueHandle file_;
    UniqueHandle mapping_;
};

void WriteError(const wchar_t * text);
