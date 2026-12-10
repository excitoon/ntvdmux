# NTVDMUX

NTVDMUX dispatches legacy Windows programs to registered compatibility providers. It checks providers in alphabetical order by identifier and runs the first valid match. Each registration combines a byte rule, executable probe, or DLL probe with an executable or DLL handler.

## Use on Windows

Install the MSI for your Windows architecture and install a provider such as Wise64. The MSI installs `ntvdmux.exe` under `Program Files\NTVDMUX`. The dispatcher launches without a console window. From `cmd.exe`, use `start /wait` to wait for the handler and read its exit code.

```bat
start "" /wait "%ProgramFiles%\NTVDMUX\ntvdmux.exe" "C:\Old Apps\SETUP.EXE" /S
```

Providers register under `HKLM\SOFTWARE\NtVdmux\Providers`. Use `ProbeRule`, `ProbeExe`, or `ProbeDll` to identify targets and `ExecuteExe` or `ExecuteDll` to run matches. `ProbeExe` and `ExecuteExe` each store the executable path and optional argument template in one value. Wise64's MSI registers `wise64.dll` for both roles. [Provider contract](PROVIDERS.md)

DLL providers can use the public Bazel target `//:provider_api` for the ABI header. [ntvdmux_provider.h](ntvdmux_provider.h)

## Build and package

Use Bazelisk with Visual Studio 2022 and the Windows SDK. The ARM32 build selects SDK `10.0.22621.0`, which supplies ARM32 import libraries.

```bat
bazelisk build --config=x64 //:ntvdmux
bazelisk build --config=arm64 //:ntvdmux
bazelisk build --config=arm32 //:ntvdmux
```

The [Windows workflow](.github/workflows/build.yml) uses WiX v3 to produce an MSI for each native architecture. Each job uploads its `.exe` and `.msi` as separate downloads.

When a GitHub Release is published, the workflow attaches the three executables and three MSIs to the release. Anyone can download those files from [Releases](https://github.com/excitoon/ntvdmux/releases).
