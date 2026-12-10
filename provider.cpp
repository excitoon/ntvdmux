#include <command_line.h>
#include <ntvdmux_provider.h>
#include <provider.h>
#include <rule_eval.h>
#include <win32_rt.h>
#include <string.h>

namespace
{

constexpr wchar_t kProvidersKey[] = L"SOFTWARE\\NtVdmux\\Providers";
constexpr REGSAM kRegistryRead = KEY_READ | KEY_WOW64_64KEY;
constexpr DWORD kProbeTimeoutMs = 5000;
constexpr uint32_t kNoMatch = 3;
constexpr uint32_t kDispatcherError = 4;
constexpr size_t kRegistryKeyCapacity = 256;

struct RegistryKey
{
    HKEY handle = nullptr;

    RegistryKey() = default;
    RegistryKey(const RegistryKey &) = delete;
    RegistryKey & operator=(const RegistryKey &) = delete;

    ~RegistryKey()
    {
        if (handle)
        {
            RegCloseKey(handle);
        }
    }
};

class Module
{
  public:
    Module() = default;
    Module(const Module &) = delete;
    Module & operator=(const Module &) = delete;

    Module & operator=(Module && other) noexcept
    {
        HMODULE previous = handle;
        handle = other.handle;
        other.handle = previous;
        return *this;
    }

    ~Module()
    {
        if (handle)
        {
            FreeLibrary(handle);
        }
    }

    HMODULE handle = nullptr;
};

struct Provider
{
    HeapBuffer<wchar_t> display_name;
    HeapBuffer<wchar_t> probe_rule;
    HeapBuffer<wchar_t> probe_exe;
    HeapBuffer<wchar_t> probe_dll;
    HeapBuffer<wchar_t> probe_export;
    HeapBuffer<wchar_t> execute_exe;
    HeapBuffer<wchar_t> execute_dll;
    HeapBuffer<wchar_t> execute_export;
};

struct Invocation
{
    const wchar_t * target_path;
    const wchar_t * arguments;
    const wchar_t * working_dir;
    const uint8_t * file_view;
    size_t file_size;
};

struct Selection
{
    wchar_t id[kRegistryKeyCapacity]{};
    Module module;
    PFN_NTVDMUX_RUN run = nullptr;
    HeapBuffer<wchar_t> executable;
    HeapBuffer<wchar_t> command_line;
    HeapBuffer<wchar_t> arguments;
};

struct ProviderId
{
    wchar_t text[kRegistryKeyCapacity];
};

enum class ProviderState
{
    Skip,
    Invalid,
    Ready
};

void ReportProvider(const wchar_t * provider, const wchar_t * error)
{
    WriteError(L"ntvdmux: provider ");
    WriteError(provider);
    WriteError(L": ");
    WriteError(error);
    WriteError(L"\n");
}

bool ReadDword(HKEY key, const wchar_t * name, DWORD & value)
{
    DWORD type = 0;
    DWORD bytes = sizeof(DWORD);
    DWORD data = 0;
    const LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(&data), &bytes);
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return true;
    }
    if (status != ERROR_SUCCESS || type != REG_DWORD || bytes != sizeof(DWORD))
    {
        return false;
    }
    value = data;
    return true;
}

bool ReadText(HKEY key, const wchar_t * name, HeapBuffer<wchar_t> & value)
{
    DWORD type = 0;
    DWORD bytes = 0;
    const LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes);
    if (status == ERROR_FILE_NOT_FOUND)
    {
        return true;
    }

    if (status != ERROR_SUCCESS || type != REG_SZ || bytes < sizeof(wchar_t) ||
        bytes % sizeof(wchar_t) || bytes > kCommandLineCapacity * sizeof(wchar_t) ||
        !value.Allocate(bytes / sizeof(wchar_t)))
    {
        return false;
    }

    const DWORD capacity = bytes;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(value.Get()), &bytes) != ERROR_SUCCESS ||
        type != REG_SZ || bytes < sizeof(wchar_t) || bytes > capacity || bytes % sizeof(wchar_t))
    {
        return false;
    }

    const size_t count = bytes / sizeof(wchar_t);
    return value.Get()[count - 1] == L'\0' && static_cast<size_t>(lstrlenW(value.Get())) == count - 1;
}

ProviderState ReadProvider(HKEY key, Provider & provider)
{
    DWORD version = 1;
    DWORD enabled = 1;
    if (!ReadDword(key, L"Version", version) || !ReadDword(key, L"Enabled", enabled) || enabled > 1)
    {
        return ProviderState::Invalid;
    }
    if (version != 1 || enabled == 0)
    {
        return ProviderState::Skip;
    }

    if (!ReadText(key, L"DisplayName", provider.display_name) ||
        !ReadText(key, L"ProbeRule", provider.probe_rule) || !ReadText(key, L"ProbeExe", provider.probe_exe) ||
        !ReadText(key, L"ProbeDll", provider.probe_dll) || !ReadText(key, L"ProbeExport", provider.probe_export) ||
        !ReadText(key, L"ExecuteExe", provider.execute_exe) || !ReadText(key, L"ExecuteDll", provider.execute_dll) ||
        !ReadText(key, L"ExecuteExport", provider.execute_export))
    {
        return ProviderState::Invalid;
    }

    const int probes = (provider.probe_rule ? 1 : 0) + (provider.probe_exe ? 1 : 0) + (provider.probe_dll ? 1 : 0);
    const int handlers = (provider.execute_exe ? 1 : 0) + (provider.execute_dll ? 1 : 0);
    if (probes != 1 || handlers != 1 || (provider.probe_export && !provider.probe_dll) ||
        (provider.execute_export && !provider.execute_dll) ||
        (provider.probe_dll && !IsAbsolutePath(provider.probe_dll.Get())) ||
        (provider.execute_dll && !IsAbsolutePath(provider.execute_dll.Get())))
    {
        return ProviderState::Invalid;
    }
    return ProviderState::Ready;
}

bool CopyText(HeapBuffer<wchar_t> & output, const wchar_t * text)
{
    const size_t length = static_cast<size_t>(lstrlenW(text)) + 1;
    if (!output.Allocate(length))
    {
        return false;
    }
    memcpy(output.Get(), text, length * sizeof(wchar_t));
    return true;
}

bool RunChild(const wchar_t * executable, wchar_t * command_line, const wchar_t * working_dir,
    DWORD timeout, DWORD flags, DWORD & result)
{
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable, command_line, nullptr, nullptr, FALSE, flags, nullptr, working_dir,
        &startup, &process))
    {
        return false;
    }

    UniqueHandle child(process.hProcess);
    CloseHandle(process.hThread);
    const DWORD wait = WaitForSingleObject(child.Get(), timeout);
    if (wait == WAIT_TIMEOUT)
    {
        if (TerminateProcess(child.Get(), kDispatcherError))
        {
            WaitForSingleObject(child.Get(), kProbeTimeoutMs);
        }
        return false;
    }
    return wait == WAIT_OBJECT_0 && GetExitCodeProcess(child.Get(), &result);
}

int32_t ScoreExecutable(const Provider & provider, const Invocation & input)
{
    HeapBuffer<wchar_t> executable(kCommandLineCapacity);
    HeapBuffer<wchar_t> command_line(kCommandLineCapacity);
    const wchar_t * arg_template = nullptr;
    if (!executable || !command_line || !ParseExecutableCommand(provider.probe_exe.Get(), executable.Get(),
        kCommandLineCapacity, arg_template))
    {
        return -1;
    }
    if (!*arg_template)
    {
        arg_template = L"--probe \"%m\"";
    }

    DWORD result = 0;
    if (!BuildCommandLine(executable.Get(), arg_template, input.target_path, input.arguments,
        command_line.Get(), kCommandLineCapacity) ||
        !RunChild(executable.Get(), command_line.Get(), input.working_dir,
            kProbeTimeoutMs, CREATE_NO_WINDOW, result) || result > 100)
    {
        return -1;
    }
    return static_cast<int32_t>(result);
}

bool IsDll(const MappedFile & file)
{
    IMAGE_DOS_HEADER dos{};
    if (file.size < sizeof(dos))
    {
        return false;
    }
    memcpy(&dos, file.view, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < static_cast<LONG>(sizeof(dos)))
    {
        return false;
    }

    const auto offset = static_cast<size_t>(dos.e_lfanew);
    DWORD signature = 0;
    IMAGE_FILE_HEADER header{};
    if (offset > file.size || file.size - offset < sizeof(signature) + sizeof(header))
    {
        return false;
    }
    memcpy(&signature, file.view + offset, sizeof(signature));
    memcpy(&header, file.view + offset + sizeof(signature), sizeof(header));
    return signature == IMAGE_NT_SIGNATURE && (header.Characteristics & IMAGE_FILE_DLL) != 0;
}

bool ConvertExportName(const wchar_t * name, HeapBuffer<char> & ascii)
{
    const auto length = static_cast<size_t>(lstrlenW(name));
    if (length == 0 || !ascii.Allocate(length + 1))
    {
        return false;
    }
    for (size_t i = 0; i < length; ++i)
    {
        if (name[i] > 0x7f)
        {
            return false;
        }
        ascii.Get()[i] = static_cast<char>(name[i]);
    }
    return true;
}

FARPROC LoadProviderExport(const wchar_t * path, const wchar_t * export_name, const char * default_export,
    Module & module)
{
    HeapBuffer<char> name;
    if (export_name && !ConvertExportName(export_name, name))
    {
        return nullptr;
    }

    MappedFile dll;
    if (!dll.Open(path) || !IsDll(dll))
    {
        return nullptr;
    }

    module.handle = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    return module.handle ? GetProcAddress(module.handle, name ? name.Get() : default_export) : nullptr;
}

int32_t ScoreDll(const Provider & provider, const Invocation & input, Module & module, NTVDMUX_PROBE_CTX & ctx)
{
    const auto probe = reinterpret_cast<PFN_NTVDMUX_PROBE>(LoadProviderExport(provider.probe_dll.Get(),
        provider.probe_export.Get(), "NtvdmuxProbe", module));
    if (!probe)
    {
        return -1;
    }

    ctx = NTVDMUX_PROBE_CTX{};
    ctx.abi_version = NTVDMUX_ABI_VERSION;
    ctx.struct_size = sizeof(ctx);
    ctx.target_path = input.target_path;
    ctx.file_view = input.file_view;
    ctx.file_size = input.file_size;
    return probe(&ctx);
}

template <size_t N>
bool IsTerminated(const wchar_t (&text)[N])
{
    for (const wchar_t ch : text)
    {
        if (ch == L'\0')
        {
            return true;
        }
    }
    return false;
}

// Providers use ASCII identifiers, so ordering needs only ASCII case folding.
int CompareId(const wchar_t * a, const wchar_t * b)
{
    for (;; ++a, ++b)
    {
        const wchar_t left = *a >= L'A' && *a <= L'Z' ? *a + (L'a' - L'A') : *a;
        const wchar_t right = *b >= L'A' && *b <= L'Z' ? *b + (L'a' - L'A') : *b;
        if (left != right || !left)
        {
            return left - right;
        }
    }
}

bool ReadProviderIds(HKEY root, HeapBuffer<ProviderId> & ids, DWORD & count)
{
    DWORD capacity = 0;
    if (RegQueryInfoKeyW(root, nullptr, nullptr, nullptr, &capacity, nullptr, nullptr, nullptr, nullptr, nullptr,
        nullptr, nullptr) != ERROR_SUCCESS || !ids.Allocate(capacity))
    {
        return false;
    }

    for (count = 0; count < capacity; ++count)
    {
        DWORD length = kRegistryKeyCapacity;
        const LSTATUS status = RegEnumKeyExW(root, count, ids.Get()[count].text, &length, nullptr,
            nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        if (status != ERROR_SUCCESS)
        {
            return false;
        }
    }

    for (DWORD i = 1; i < count; ++i)
    {
        const ProviderId id = ids.Get()[i];
        DWORD j = i;
        while (j > 0 && CompareId(id.text, ids.Get()[j - 1].text) < 0)
        {
            ids.Get()[j] = ids.Get()[j - 1];
            --j;
        }
        ids.Get()[j] = id;
    }
    return true;
}

bool MakeLaunch(const Provider & provider, const Invocation & input, const NTVDMUX_PROBE_CTX & ctx,
    Selection & candidate)
{
    const wchar_t * arguments = ctx.override_args[0] ? ctx.override_args : input.arguments;
    if (provider.execute_dll && !ctx.override_exe[0])
    {
        candidate.run = reinterpret_cast<PFN_NTVDMUX_RUN>(LoadProviderExport(provider.execute_dll.Get(),
            provider.execute_export.Get(), "NtvdmuxRun", candidate.module));
        return candidate.run && CopyText(candidate.arguments, arguments);
    }

    const wchar_t * arg_template = L"\"%m\" %c";
    if (provider.execute_exe)
    {
        const wchar_t * configured_template = nullptr;
        if (!candidate.executable.Allocate(kCommandLineCapacity) ||
            !ParseExecutableCommand(provider.execute_exe.Get(), candidate.executable.Get(), kCommandLineCapacity,
                configured_template))
        {
            return false;
        }
        if (*configured_template)
        {
            arg_template = configured_template;
        }
    }
    if (ctx.override_exe[0] && (!IsAbsolutePath(ctx.override_exe) || !CopyText(candidate.executable, ctx.override_exe)))
    {
        return false;
    }
    return candidate.executable && candidate.command_line.Allocate(kCommandLineCapacity) &&
           BuildCommandLine(candidate.executable.Get(), arg_template, input.target_path, arguments,
               candidate.command_line.Get(), kCommandLineCapacity);
}

bool MatchProvider(HKEY root, const wchar_t * id, const Invocation & input, NTVDMUX_PROBE_CTX & ctx,
    Selection & winner)
{
    RegistryKey key;
    if (RegOpenKeyExW(root, id, 0, kRegistryRead, &key.handle) != ERROR_SUCCESS)
    {
        ReportProvider(id, L"could not open registration");
        return false;
    }

    Provider provider;
    const ProviderState state = ReadProvider(key.handle, provider);
    if (state == ProviderState::Skip)
    {
        return false;
    }
    if (state == ProviderState::Invalid)
    {
        ReportProvider(id, L"invalid registration");
        return false;
    }
    const wchar_t * label = provider.display_name && provider.display_name.Get()[0] ? provider.display_name.Get() : id;

    Selection candidate;
    Module probe_module;
    ctx.override_exe[0] = L'\0';
    ctx.override_args[0] = L'\0';
    ctx.match_reason[0] = L'\0';
    int32_t score = 0;
    if (provider.probe_rule)
    {
        const RuleResult result = EvaluateProbeRule(provider.probe_rule.Get(), input.file_view, input.file_size);
        if (result == RuleResult::Invalid)
        {
            ReportProvider(label, L"invalid ProbeRule");
            return false;
        }
        score = result == RuleResult::Match ? 1 : 0;
    }
    else if (provider.probe_exe)
    {
        score = ScoreExecutable(provider, input);
    }
    else
    {
        score = ScoreDll(provider, input, probe_module, ctx);
    }

    if (score < 0 || score > 100)
    {
        ReportProvider(label, L"probe failed or returned an invalid result");
        return false;
    }
    if (score == 0)
    {
        return false;
    }
    if (!IsTerminated(ctx.override_exe) || !IsTerminated(ctx.override_args) || !IsTerminated(ctx.match_reason))
    {
        ReportProvider(label, L"probe returned an unterminated string");
        return false;
    }

    if (!MakeLaunch(provider, input, ctx, candidate))
    {
        ReportProvider(label, L"could not resolve execution target");
        return false;
    }
    lstrcpynW(candidate.id, id, kRegistryKeyCapacity);
    winner = static_cast<Selection &&>(candidate);
    return true;
}

} // namespace

uint32_t RunProviders(const wchar_t * target_path, const wchar_t * arguments, const wchar_t * working_dir,
    MappedFile & file)
{
    RegistryKey root;
    const LSTATUS open = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kProvidersKey, 0, kRegistryRead, &root.handle);
    if (open == ERROR_FILE_NOT_FOUND || open == ERROR_PATH_NOT_FOUND)
    {
        WriteError(L"ntvdmux: no providers are registered\n");
        return kNoMatch;
    }
    if (open != ERROR_SUCCESS)
    {
        WriteError(L"ntvdmux: could not read provider registry\n");
        return kDispatcherError;
    }

    HeapBuffer<NTVDMUX_PROBE_CTX> ctx(1);
    if (!ctx)
    {
        WriteError(L"ntvdmux: could not allocate probe context\n");
        return kDispatcherError;
    }
    HeapBuffer<ProviderId> ids;
    DWORD count = 0;
    if (!ReadProviderIds(root.handle, ids, count))
    {
        WriteError(L"ntvdmux: could not enumerate providers\n");
        return kDispatcherError;
    }

    const Invocation input{target_path, arguments, working_dir, file.view, file.size};
    Selection winner;
    bool matched = false;
    for (DWORD i = 0; i < count; ++i)
    {
        if (MatchProvider(root.handle, ids.Get()[i].text, input, *ctx.Get(), winner))
        {
            matched = true;
            break;
        }
    }
    file.Close();

    if (!matched)
    {
        WriteError(L"ntvdmux: no matching provider\n");
        return kNoMatch;
    }
    if (winner.run)
    {
        return winner.run(target_path, winner.arguments.Get(), working_dir);
    }

    DWORD result = 0;
    if (!RunChild(winner.executable.Get(), winner.command_line.Get(), working_dir, INFINITE, 0, result))
    {
        ReportProvider(winner.id, L"could not start or wait for the handler");
        return kDispatcherError;
    }
    return result;
}
