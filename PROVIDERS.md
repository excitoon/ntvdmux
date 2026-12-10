# NTVDMUX provider contract

NTVDMUX receives a legacy executable path, its original argument tail, and the caller's working directory. Wise64 implements this provider contract for legacy Wise installers.

## Registry

Each provider has a subkey under `HKLM\SOFTWARE\NtVdmux\Providers`. Installers and the dispatcher use the 64-bit view on 64-bit Windows and the ordinary view on native 32-bit Windows. Use unique ASCII identifiers such as `10_wise64`. [Windows registry views](https://learn.microsoft.com/en-us/windows/win32/winprog64/accessing-an-alternate-registry-view)

Each provider registers exactly one probe (`ProbeRule`, `ProbeExe`, or `ProbeDll`) and exactly one execution route (`ExecuteExe` or `ExecuteDll`). Any probe can pair with either execution route. A DLL probe and a DLL handler can be in the same file or in different files.

`REG_SZ` values are limited to 32,766 UTF-16 code units plus the terminating NUL.

| Value | Registry type | Contract |
| --- | --- | --- |
| `Version` | `REG_DWORD` | `1`, default if absent. Skip unsupported versions. |
| `Enabled` | `REG_DWORD` | `1` enables, `0` disables. Defaults to `1`. |
| `DisplayName` | `REG_SZ` | Optional name for diagnostics. Defaults to the subkey name. |
| `ProbeRule` | `REG_SZ` | Expression evaluated against the original file bytes. |
| `ProbeExe` | `REG_SZ` | Absolute executable path followed by an optional argument template. Default template is `--probe "%m"`. |
| `ProbeDll` | `REG_SZ` | Absolute path to a probe DLL compatible with the dispatcher's ABI. |
| `ProbeExport` | `REG_SZ` | Optional case-sensitive ASCII export name for `ProbeDll` only. Defaults to `NtvdmuxProbe`. |
| `ExecuteExe` | `REG_SZ` | Absolute executable path followed by an optional argument template. Default template is `"%m" %c`. |
| `ExecuteDll` | `REG_SZ` | Absolute path to a handler DLL compatible with the dispatcher's ABI. |
| `ExecuteExport` | `REG_SZ` | Optional case-sensitive ASCII export name for `ExecuteDll` only. Defaults to `NtvdmuxRun`. |

The registry schema uses `Version = 1`. The dispatcher supplies the DLL probe's ABI version through the probe context.

`ProbeRule` uses unsigned decimal and hexadecimal (`0x` or `0X`) literals, `size`, parentheses, unary `+`, addition and subtraction, comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`), and short-circuit `&&` and `||`. `byte[offset]`, `word[offset]`, `dword[offset]`, and `qword[offset]` read unsigned little-endian values at absolute offsets. The rule `word[0] == 0x5a4d && word[dword[0x3c]] == 0x454e` checks for an MZ header pointing at NE magic.

Operands use unsigned 64-bit arithmetic. Precedence from highest to lowest is unary `+`, binary `+` and `-`, relational comparisons, equality comparisons, `&&`, then `||`. Parentheses and dereference brackets can nest up to 64 levels. Both operands of a logical expression must be syntactically valid. Overflow, underflow, and out-of-bounds reads reject the candidate when they occur in an evaluated operand.

A nonzero `ProbeRule` expression matches. Executable and DLL probes return `0` for no match or `1`–`100` for a match. NTVDMUX checks provider identifiers in ascending order after ASCII case folding and selects the first match with a valid execution route. It reports invalid registrations and failed probes and continues to the next provider. The selected handler's launch or return status ends the request.

## Child-process probe and execution

The direct dispatcher form is `ntvdmux.exe <target> [arguments]`. NTVDMUX resolves a relative target against the original working directory. It keeps the arguments after the target as raw UTF-16 command-line text after the separating whitespace, preserving quotes, empty quoted arguments, whitespace within the tail, and backslashes.

`ProbeExe` and `ExecuteExe` start with the absolute executable path. Use one pair of double quotes around a path containing spaces or tabs. An unquoted path ends at the first space or tab. After the path, a space or tab separates the optional argument template. The dispatcher substitutes the following tokens in the template.

| Substitution | Meaning |
| --- | --- |
| `"%m"` | One complete argument containing the absolute original target path. The dispatcher encodes it with Windows argument quoting. |
| `%c` | Raw argument tail. A probe receives the original tail. Execution receives the effective tail after any DLL probe override. Use `%c` once as a standalone final token outside quotes. An empty tail omits the token and its separator. |
| `%%` | A literal `%` in the template. |

The dispatcher treats the template as trusted provider configuration and rejects malformed substitutions. Expansion runs once on the configured template. NTVDMUX starts the executable directly through `CreateProcessW` with the absolute path as `lpApplicationName`, a mutable command line starting with its quoted `argv[0]`, and the original directory as `lpCurrentDirectory`. The child inherits the caller's environment and runs at the caller's privilege level. [CreateProcessW](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessw), [Windows argument parsing](https://learn.microsoft.com/en-us/windows/win32/api/shellapi/nf-shellapi-commandlinetoargvw)

A probe executable must finish within five seconds, avoid UI and installation side effects, and exit with a result in `0`–`100`. Launch failure, timeout, and exit codes outside that range are probe failures. NTVDMUX attempts to terminate a probe that times out. Probe stdout is diagnostic only. A selected handler can show UI and run until completion. NTVDMUX returns its full Windows exit code, including nonzero results. The dispatcher itself returns `2` for invalid input, `3` for no match, and `4` for dispatcher or handler launch failure. It writes diagnostics to stderr when the caller provides that handle. It also passes through those same values when a handler returns them.

## Native provider ABI

The public Bazel target `//:provider_api` supplies the ABI v1 header. Preserve its default Win32 packing, C linkage, `__stdcall` signatures, and field order. The DLL and the dispatcher must share the same process ABI. Export names must match the configured names exactly, including on architectures where the linker decorates `__stdcall` symbols. [ntvdmux_provider.h](ntvdmux_provider.h)

With `MAX_PATH = 260`, the v1 context is 3,100 bytes on Windows x86 and ARM32, and 3,112 bytes on Windows x64 and ARM64.

The dispatcher calls the `ProbeDll` export with signature `int32_t __stdcall (NTVDMUX_PROBE_CTX *)`. The context contains `abi_version = 1`, `struct_size = sizeof(NTVDMUX_PROBE_CTX)`, an absolute UTF-16 `target_path`, a read-only `file_view` of `file_size` bytes, and zeroed output arrays. An empty file has a null view and a size of zero. Before reading later fields, the probe requires an exact match for both the ABI version and `sizeof(NTVDMUX_PROBE_CTX)`. During the call it can inspect the bytes and use `target_path` to locate related files, such as a sibling `INSTALL.LOG`. A probe performs read-only detection and execution runs independently of probe state. DLL probes use the same return range as executable probes.

The optional output arrays are `override_exe[MAX_PATH]`, `override_args[1024]`, and `match_reason[256]`. Outputs must fit with a terminating NUL. Out-of-range return values and malformed outputs reject the candidate. A nonempty `override_args` becomes the effective raw argument tail. An empty `override_args` uses the caller's original tail. `match_reason` is diagnostic text.

A nonempty `override_exe` must be an absolute executable path. It selects child-process execution ahead of the configured route. With `ExecuteExe`, the dispatcher uses its argument template with the override path. With `ExecuteDll`, it uses the default executable template `"%m" %c`. The registration still requires exactly one execution route, and overrides apply only to the selected provider.

When `ExecuteDll` supplies the handler, the dispatcher calls its export with signature `uint32_t __stdcall (const wchar_t * target_path, const wchar_t * effective_args, const wchar_t * working_dir)`. The handler receives the target path, the effective raw argument tail, and the caller's working directory. An absent effective argument tail is the empty string. The handler uses `working_dir` to resolve relative paths. Its return value has the same meaning as a handler exit code.

## Executable probe and handler example

This example shows an all-executable registration using Wise64's standalone commands.

| Value | Example |
| --- | --- |
| Provider subkey | `10_wise64` |
| `Version` | `1` |
| `ProbeExe` | `"C:\Program Files\Wise64\wise64.exe" --probe "%m"` |
| `ExecuteExe` | `"C:\Program Files\Wise64\wise64.exe" "%m" %c` |

For `ntvdmux.exe "C:\Old Apps\SETUP.EXE" /S ""`, the probe sees `wise64.exe --probe "C:\Old Apps\SETUP.EXE"`. The handler sees `wise64.exe "C:\Old Apps\SETUP.EXE" /S ""`. Both are launched with the configured full path to `wise64.exe` and the caller's working directory.

## Wise64 MSI registration

The Wise64 MSI registers the installed `wise64.dll` for both roles and sets the export names explicitly.

| Value | Example |
| --- | --- |
| Provider subkey | `10_wise64` |
| `Version` | `1` |
| `ProbeDll` | `C:\Program Files\Wise64\wise64.dll` |
| `ProbeExport` | `NtvdmuxProbe` |
| `ExecuteDll` | `C:\Program Files\Wise64\wise64.dll` |
| `ExecuteExport` | `NtvdmuxRun` |

For Windows acceptance, exercise a match and a nonmatch for each probe type, both execution routes, DLLs with a matching architecture, and command-line round trips with spaces, Unicode, escaped quotes, empty arguments, and trailing backslashes. Check that the first valid provider is selected when multiple providers match and that the handler's exit code reaches the caller. For Wise64, also test the legacy uninstaller with and without a usable sibling log because the current probe can accept a case that execution rejects.
