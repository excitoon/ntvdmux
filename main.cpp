#include <command_line.h>
#include <provider.h>
#include <win32_rt.h>

namespace
{

constexpr uint32_t kInvalidInput = 2;
constexpr uint32_t kDispatcherError = 4;

bool IsInvalidTargetError(DWORD error)
{
    switch (error)
    {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:
        case ERROR_BAD_NETPATH:
        case ERROR_BAD_NET_NAME:
        case ERROR_INVALID_NAME:
        case ERROR_BAD_PATHNAME:
        case ERROR_FILENAME_EXCED_RANGE:
        case ERROR_DIRECTORY:
            return true;
        default:
            return false;
    }
}

uint32_t Run()
{
    HeapBuffer<wchar_t> input(kCommandLineCapacity);
    HeapBuffer<wchar_t> target(kCommandLineCapacity);
    HeapBuffer<wchar_t> working_dir(kCommandLineCapacity);
    if (!input || !target || !working_dir)
    {
        WriteError(L"ntvdmux: could not allocate command-line buffers\n");
        return kDispatcherError;
    }

    const wchar_t * arguments = nullptr;
    if (!ParseCommandLine(GetCommandLineW(), input.Get(), kCommandLineCapacity, arguments))
    {
        WriteError(L"Usage: ntvdmux.exe <target> [arguments]\n");
        return kInvalidInput;
    }

    const auto capacity = static_cast<DWORD>(kCommandLineCapacity);
    const DWORD directory_length = GetCurrentDirectoryW(capacity, working_dir.Get());
    if (!directory_length || directory_length >= capacity)
    {
        WriteError(L"ntvdmux: could not read the working directory\n");
        return kDispatcherError;
    }

    const DWORD target_length = GetFullPathNameW(input.Get(), capacity, target.Get(), nullptr);
    if (!target_length || target_length >= capacity || !IsAbsolutePath(target.Get()))
    {
        WriteError(L"ntvdmux: invalid target path\n");
        return kInvalidInput;
    }

    MappedFile file;
    if (!file.Open(target.Get()))
    {
        const DWORD error = GetLastError();
        WriteError(L"ntvdmux: could not open or map target: ");
        WriteError(target.Get());
        WriteError(L"\n");
        return IsInvalidTargetError(error) ? kInvalidInput : kDispatcherError;
    }

    return RunProviders(target.Get(), arguments, working_dir.Get(), file);
}

} // namespace

extern "C" void WINAPI EntryPoint()
{
    ExitProcess(Run());
}
