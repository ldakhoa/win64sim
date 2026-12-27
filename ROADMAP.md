# Win64Sim roadmap

The goal is to run a developer’s own ARM64 simulator app on Windows, interact
with it and verify the result from a test runner. Today you can do that with
[Counter](README.md#try-counter), a sample that supplies its own drawing,
input and accessibility code. Running a UIKit app still requires a working
simulator runtime and a responsive home screen.

## Next steps

1. **Publish a reproducible source preview (M7.1).** Start from a clean
   clone, build the guests without an SDK and run the [same checks](README.md#run-the-milestone-checks)
   on Windows x64 and Linux x64. Verify the Windows kit without a compiler
   on the search path. Record Windows 11 on Arm results separately.
2. **Trace runtime startup (M14).** Follow the loader from image mapping
   through library initialization to `main`. For each unsupported operation,
   add a small example that contributors can build and share. Prioritize
   failures that block several programs or services.
3. **Verify boot before app automation (M15–M17).** Check service replies,
   fresh frames and accessibility together. A running process alone cannot
   establish readiness.

A Windows download is a separate release. Each build needs matching source,
pinned dependencies, build instructions, checksums and a review of the
[licenses and runtime DLLs](docs/dependencies.md#windows-staging).

## Runtime milestones

All four goals remain open. The middle column describes the tests available
in this checkout. The last column describes what would establish support.

| Milestone | What works in the test environment | What remains to verify |
| --- | --- | --- |
| [M14 · Loader](docs/architecture.md#self-relocating-loader) | A self-relocating ARM64 linker loads three libraries. A missing helper stops startup before constructors run. | Use a specified runtime’s own `dyld_sim` to reach `main` in a trusted console program. Verify the loaded images and exit code. |
| [M15 · Boot](docs/architecture.md#fixture-boot) | `wait fixture` checks a live service reply against the Home screen and its accessibility tree. `wait home` rejects the test device. | Start `launchd_sim` through simhost and reach a responsive SpringBoard. Shut down cleanly, cold boot again and repeat all three checks. |
| [M16 · UIKit](docs/architecture.md#application-lifecycle) | Counter accepts taps and text, saves changes on clean exit and clears them on uninstall. | Install a developer-owned UIKit build. Confirm the same edits in a screenshot and the accessibility tree, then terminate, relaunch and uninstall. |
| [M17 · Automation](docs/architecture.md#local-fixture-leases) | A local client leases one disposable device. The worker refuses stale identities and quarantines incomplete cleanup. | Run two independent sessions against ready devices. Verify routing, disconnects, expiry and name reuse. Release a slot only after confirming that the device and its directory are gone. |

Run `win64sim.exe runtime inspect --json` to see the current capabilities.
Keep `iosRuntime`, `iosHome`, `uikit` and `iosFleet` disabled until each has
the evidence above. The number of implemented loader helpers measures only
that interface.

Use a simulator runtime only with permission for the specific software,
host and use. Assess remote operation separately. Keep SDKs, runtime files,
private captures and device data out of Git, CI and downloadable kits.
Contributors can work on the examples below without access to a runtime.

## Working examples

The [architecture guide](docs/architecture.md) explains how each part works.
The [behavior suite](tests/verify.py) exercises these milestones with
programs built from the [guest sources](tests/build-guests.sh).

| Milestone | Observable result |
| --- | --- |
| [M1–M4 · Execution and services](docs/architecture.md#service-domains) | `hello.macho` prints `Win64Sim ARM64 OK` and exits with 23. A queued Mach request survives a service restart. |
| [M5 · Dynamic linking](docs/architecture.md#guest-dynamic-linking) | Replacing a library changes the same executable’s exit code from 42 to 55. |
| [M6 · Library startup](docs/architecture.md#library-startup) | `startup.macho` prints `init 12354` before `main`. Removing the optional library changes the order to `1234`. |
| [M7 · Darwin calls](docs/architecture.md#darwin-runtime-calls) | `runtime.macho` reports four images, a 125/3 timebase and successful memory protection, then exits with 42. |
| [M8 · Main thread](docs/architecture.md#thread-specific-data) | A constructor and `main` agree on thread identity and key values. Invalid keys and call sites fail. |
| [M9 · Concurrency](docs/architecture.md#concurrent-guest-threads) | Two threads each keep their own `errno`. Both shared counters reach 256 and four destructors run. |
| [M10 · Cache](docs/architecture.md#fixture-cache) | Changing the provider of a re-export changes the exit code from 52 to 71 without relinking the program. |
| [M11 · Device services](docs/architecture.md#per-device-services) | Two devices use the same service names. Stopping one leaves the other running. |
| [M12 · Bundles and CLI](docs/architecture.md#fixture-bundles-and-cli) | Two devices run different versions of Counter. Removing one installation leaves the other intact. |
| [M13 · Windows viewer](docs/architecture.md#frame-ring-and-viewer) | A tap updates the count, pixels and accessible value on the selected device. A second window stays unchanged. |

## Test a milestone

Run a focused check from the repository root after the [build](README.md#build-the-fixture-host).
For example, these Windows x64 tests cover editing and reopening Counter,
rejected input and isolation between devices.

```powershell
python -B tests/verify.py build/arm64host.exe build-guests Execution.test_app_round_trip Execution.test_app_input_guards Execution.test_app_device_isolation
```

For each change, include a successful case and a failure that stops at the
expected operation. Repeat timing-sensitive cases under contention and
check for leftover processes, mappings, Mach rights and pending replies.
See [Contributing](CONTRIBUTING.md) for the full checks.
