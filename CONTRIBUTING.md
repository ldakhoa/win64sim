# Contributing to Win64Sim

A good change starts with one observable guest behavior. For example, a program
can read its image list in a constructor and again in main. Include a second
case in which a missing library must stop that program before it runs.

## Build and test

1. Clone the project with Git. Use the [build instructions](README.md#build-the-fixture-host)
   to fetch just the required submodules. Build against the revisions recorded
   in Git. The build copies Dynarmic into the build tree before patching it.
2. Follow the [fixture instructions](README.md#run-the-milestone-checks).
   Linux produces the guest images with LLVM 18. Run the same manifest
   on Windows x64 and Linux x64. Keep Windows on Arm results separate.
3. Run `python3 -B tools/check_docs.py` and `git diff --check`.
   For packaging changes, run `python3 -B tests/source_package.py` from a
   clean checkout of the proposed commit. The archive test uses Git HEAD.
4. Submit the smallest useful reproducer and the observed result. Include
   host OS, native CPU architecture, toolchain and revision. Redact host
   paths and any information about devices, accounts and private projects.

[Hosted CI](.github/workflows/native.yml) runs native and guest tests for
pull requests to main. A Windows compiler is required to build the host.
The staged kit is also tested without the compiler on PATH. Run only
trusted programs on an isolated test machine.

## Where the code lives

| Change | Start here |
| --- | --- |
| ARM64 execution and native calls | [JIT](host/arm64jit/jit.cpp) and [handlers](host/arm64jit/handlers.cpp) |
| Linking and library startup | [ARM64 prepare](tests/dyld/prepare.c) and [loader](host/arm64jit/loader.cpp) |
| Mach IPC and task lifetime | [Session](host/darling/session.cpp) and [supervisor](host/darling/server.cpp) |
| Behavior tests | [Guest build](tests/build-guests.sh), [execution](tests/verify.py) and [prefix harness](tests/prefix.py) |

For a port, link to the matching [x86Sim](https://github.com/x86sim/x86sim)
source at a fixed revision. Explain where the Windows implementation differs.
Preserve licensing and authorship notices, date adapted code, and update the
[architecture guide](docs/architecture.md) with the supported subset and its
limits. Check the [roadmap](ROADMAP.md) before starting large changes.

## What to submit

Use small commits. Include source for all new fixtures and positive and
negative tests. Keep the code compatible with the [project licenses](NOTICE).
By contributing, you agree to license your contribution under the terms of
the files it changes. Use code you can share. Keep Apple binaries, SDK headers,
runtime caches, private logs, dumps, signing files and device captures out of
the repository and out of issue attachments.

Follow the [community guidelines](CODE_OF_CONDUCT.md). Report sensitive
issues through the [private reporting procedure](SECURITY.md).
