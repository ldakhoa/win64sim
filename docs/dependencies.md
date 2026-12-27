# Sources and distribution

The [x86Sim ARM64 backend](https://github.com/x86sim/x86sim/tree/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit)
provides the reference design and adapted files. See [NOTICE](../NOTICE)
for credits and the [build instructions](../README.md#build-the-fixture-host)
for the submodule commands. The checkout records the exact dependency
revisions. Keep the project, gitlinks and local patches together.

## Pinned source

Each link opens the upstream license or a file with the applicable notice.
The Darling server build uses its RPC generator, ring and Mach queues.
The port does not build its entire source tree.

| Component | Revision | Terms for the used subset |
| --- | --- | --- |
| dynarmic | [fb9dfb20](https://github.com/x86sim/dynarmic/blob/fb9dfb20684e3b9536238b40b97934e187fb17a2/LICENSE.txt) | 0BSD |
| darlingserver | [abefe846](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/include/darlingserver/rpc-ring.h) | GPL-3.0-or-later for the RPC and queue subset |
| fmt | [455fa19c](https://github.com/fmtlib/fmt/blob/455fa19ce3690f92d792d8c4549822634f87ec6b/LICENSE) | MIT |
| mcl | [5fc4beaf](https://github.com/azahar-emu/mcl/blob/5fc4beaf331037649b10625736b41365defb4f50/LICENSE) | MIT |
| robin-map | [91362aab](https://github.com/Tessil/robin-map/blob/91362aab8f2c63ef90bf7c21fb2c3283ded5ae48/LICENSE) | MIT |
| xbyak | [0508a0fb](https://github.com/herumi/xbyak/blob/0508a0fbe743eefb40802a0208207ac35c57a033/COPYRIGHT) | BSD-3-Clause |
| zycore | [958804c4](https://github.com/zyantific/zycore-c/blob/958804c4e26e72d40ac328f8a11fe3dd043fb74f/LICENSE) | MIT |
| zydis | [4dccded0](https://github.com/zyantific/zydis/blob/4dccded0896c210b605fad30e14548870aa27ff3/LICENSE) | MIT |

The project uses the Boost headers supplied by the build environment
([Boost Software License](https://www.boost.org/LICENSE_1_0.txt)).
The compiler, LLVM 18 guest toolchain, Git, CMake, Ninja and Python are
separate build or test prerequisites.

## Guest artifact

The cross-platform CI jobs share the exact linked guest files and their
`SHA256SUMS` manifest. CI keeps the `guest-images` artifact for one day.
[The staging script](../tools/stage_guests.py) checks the manifest against
the expected file list and hashes, then copies only those files and the
manifest into a fresh directory. It also generates `REVISION`, `LICENSE`,
`NOTICE` and `fixtures.tar` under `source/`. The tar contains the test sources,
build script and shared stub definitions from that commit. From a matching
checkout, run `python -B tools/fixture_source.py verify build-guests/source`.
To rebuild, extract the trusted source tar into an empty directory on Linux
and follow [the LLVM instructions](../README.md#get-the-guest-programs)
there. The host itself requires the project checkout with submodules.

## Windows staging

`tools/stage.py` copies the actual compiler's DLLs into an empty test kit.
It records the compiler version and copies the pinned Dynarmic and vendored
library license files. Win64Sim preserves the notices in the original source.
The host uses the MSYS2 UCRT64 distributions of
[GCC runtime libraries](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-gcc-libs)
(`libgcc_s_seh-1.dll` and `libstdc++-6.dll`) and
[winpthreads](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-libwinpthread)
(`libwinpthread-1.dll`). Check the exact package versions, GCC Runtime
Library Exception and applicable MIT and BSD notices before redistribution.

The Windows job tests the staged kit with the compiler off `PATH`. The kit
stays on the runner and is never uploaded as a workflow artifact.
A binary release needs a separate review of the packaged compiler DLLs and
their source, license texts and exceptions.
Make the corresponding source, scripts and revisions accessible alongside
any published build, with clear instructions and checksums.
