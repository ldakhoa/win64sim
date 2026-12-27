# Win64Sim

Win64Sim runs ARM64 Mach-O test programs on Windows x64. It translates ARM64
instructions to x64 at runtime and runs each program in a native Windows
process. It runs natively on Intel and AMD x64 PCs without WSL or a Linux VM.
Windows 11 on Arm can run the same x64 host through emulation.

The included [Counter app](tests/device/app.c) draws its own interface in a
Win32 window. Click **+** to increment the count, or drive the app from
PowerShell and compare a screenshot with its accessibility tree.

**Experimental source preview.** The examples use a small test environment
built from this repository. Win64Sim cannot boot iOS or run UIKit apps.
There is no sandbox. Run only trusted code in a disposable environment
without credentials or personal files. Read the [security guide](SECURITY.md)
before running a build.

[Build](#build-the-fixture-host) · [Try Counter](#try-counter) ·
[Architecture](docs/architecture.md) · [Roadmap](ROADMAP.md) ·
[Contributing](CONTRIBUTING.md)

## Build the fixture host

Use a Git checkout. The **host** is the native executable. The **guests**
are the ARM64 programs it runs. Build both from the same revision.

You need Git, CMake 3.24+, Ninja, GCC with C++20 support, Boost headers
and Python 3.9+. On Windows, use x64 Python and the MSYS2 UCRT64 packages
`mingw-w64-ucrt-x86_64-gcc` and `mingw-w64-ucrt-x86_64-boost`. Put
`ucrt64\bin` on your PowerShell `PATH` for the compiler and runtime DLLs.
Linux x64 also supports the command-line tests.

From the repository root, fetch the pinned dependencies and build the host.

```sh
git submodule update --init --depth 1 external/dynarmic external/darlingserver
git -C external/dynarmic submodule update --init --depth 1 --jobs 4 -- externals/fmt externals/mcl externals/robin-map externals/xbyak externals/zycore externals/zydis
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build --target arm64host win64sim win64sim-server --parallel 2
```

### Get the guest programs

On Linux, use Clang and LLD 18, Python 3, `file` and `sha256sum`. No SDK is required.

```sh
CLANG=clang-18 LD64=ld64.lld-18 bash tests/build-guests.sh
```

For Windows, copy the entire `build-guests` directory from Linux. You can
also extract the `guest-images` artifact from a trusted [CI run](.github/workflows/native.yml)
for the same commit into `build-guests` within one day of the run.
Check that `build-guests/SHA256SUMS` exists and [verify the included sources](docs/dependencies.md#guest-artifact)
if you used the artifact.

In PowerShell, run a guest that loads three libraries, reads the Mach clock
and changes memory protection.

```powershell
.\build\arm64host.exe .\build-guests\runtime.macho
$LASTEXITCODE
```

Expect `images=4 timebase=125/3 vm=ok`. **Exit code 42 means this test passed.**

## Try Counter

In a fresh PowerShell session with the same tools on `PATH`, run the following
from the repository root. The launcher prints the path of a new test device.
Every command uses that path to select the same device.

```powershell
$env:WIN64SIM_GUESTS = (Resolve-Path .\build-guests).Path
$env:WIN64SIM_HOME = (New-Item -ItemType Directory -Path (Join-Path $env:TEMP ([guid]::NewGuid()))).FullName
$sim = '.\build\win64sim.exe'
$phone = & $sim device create --model FixturePhone --os fixture Demo
if ($LASTEXITCODE -ne 0) { throw 'Device creation failed' }
try {
    & $sim --phone $phone start
    & $sim --phone $phone wait fixture
    & $sim --phone $phone install (Resolve-Path .\build-guests\Bundles\2\Counter.app).Path
    & $sim --phone $phone launch org.win64sim.counter
    & $sim --phone $phone tap '92,347' --after none
    & $sim --phone $phone tap '123,476' --after none
    & $sim --phone $phone type 'AB 42' --after none
    & $sim --phone $phone snapshot --json
    & $sim --phone $phone screenshot (Join-Path $env:WIN64SIM_HOME 'counter.png')
    & $sim --phone $phone view
} finally {
    & $sim device delete $phone --stop
}
```

The first tap increments the count to **1**. The second focuses the label
field so it can accept **AB 42**. Look for both values in the JSON and the
window. Close the window to stop and delete the device. The screenshot
remains in `$env:WIN64SIM_HOME`. Omit the `view` command to run headless.

## Run the milestone checks

[Build or download the guests](#get-the-guest-programs), then build the test
targets and run CTest on either host.

```sh
cmake -S . -B build -DWIN64SIM_GUESTS=build-guests
cmake --build build --target ports-test session-test complex-test domain-test images-test runtime-test thread-data-test --parallel 2
ctest --test-dir build --output-on-failure --no-tests=error
```

Run the [behavior suite](tests/verify.py) for your host.

| Host | Command |
| --- | --- |
| Windows x64 | `python -B tests/verify.py build/arm64host.exe build-guests` |
| Windows 11 on Arm with x64 emulation | `python -B tests/verify.py build/arm64host.exe build-guests --windows-on-arm` |
| Linux x64 | `python3 -B tests/verify.py build/arm64host build-guests` |

To assemble a [local Windows kit](docs/dependencies.md#windows-staging),
run `python -B tools/stage.py build build-guests build-kit` with a new
destination directory. From `build-kit`, run `python -B verify.py arm64host.exe guests`
in a fresh shell without the compiler on `PATH`. Add `--windows-on-arm` on Arm.

## License

Win64Sim uses [GPL-3.0-or-later](LICENSE) except where specified. The Windows
Dynarmic changes use 0BSD. See [NOTICE](NOTICE) for attribution and the
[dependency guide](docs/dependencies.md) for component licenses.
