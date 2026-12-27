# Execution boundary

Win64Sim ports a small part of [x86Sim's process model](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/docs/ARCHITECTURE.md)
to a native x64 process. Each host runs one ARM64 program. The dynamic
path also runs a guest linker and its libraries. LLVM builds all test
images for the iOS Simulator target without an SDK.

```text
native arm64host process
  └─ arm64jit shared library
       ├─ map_macho → executable and optional ARM64 guest linker
       ├─ dynamic images → run prepare, bind and initialize dependencies
       ├─ GuestThread → x86Sim's Dynarmic fork → x64 code cache
       └─ CallSVC → Darwin register convention
            ├─ dyld helpers and libsystem_kernel thunks → process state, clock, private VM
            ├─ write to stdout or exit
            └─ Mach traps → arm64host → generated Darling RPC client
                  └─ RPC ring + OS wakeup → win64sim-server
                        ├─ per-task names, rights and lifetimes
                        ├─ task-port MIG → bootstrap or VM object
                        └─ Darling Mach queues → destination task
```

## What comes from x86Sim

The reference revision is [745e0d4](https://github.com/x86sim/x86sim/tree/745e0d4ab9d941dfe656003030605ce4ffd7a4ae).
The code here is a modified subset. The links identify the corresponding
upstream entry points.

| Upstream | Win64Sim |
| --- | --- |
| [arm64host](https://github.com/x86sim/x86sim/blob/745e0d4/host/arm64host/arm64host.c) | The native loader binds the shared library and the host calls `a64_host_main`. No ELF bridge is needed on Windows. |
| [Image mapping](https://github.com/x86sim/x86sim/blob/745e0d4/linux/arm64jit/host.cpp#L90) | Map a thin ARM64 executable. Use `LC_MAIN` directly for the original fixtures. [Dynamic images](#guest-dynamic-linking) enter the ARM64 test linker first via `LC_UNIXTHREAD`. |
| [Guest thread](https://github.com/x86sim/x86sim/blob/745e0d4/linux/arm64jit/a64.h#L49) and [call setup](https://github.com/x86sim/x86sim/blob/745e0d4/linux/arm64jit/jit.cpp#L1076) | Hold register pointers into Dynarmic state. Set an aligned stack, guest PC and link register. Limit memory callbacks to mapped guest ranges. |
| [SVC dispatch](https://github.com/x86sim/x86sim/blob/745e0d4/linux/arm64jit/jit.cpp#L1221) and [return stub](https://github.com/x86sim/x86sim/blob/745e0d4/linux/arm64jit/boundary.cpp#L36) | Keep guest system calls on `svc #0x80`. Returning from `_main` reaches the host exit stub at `svc #0xffff`. The [C fixture](../tests/guest/weighted.c) exercises a compiled call and returns 42 through this stub. |
| [XNU routing](https://github.com/x86sim/x86sim/blob/745e0d4/linux/arm64jit/handlers.cpp#L1191) | Read `x16` as a 64-bit number on both hosts. BSD errors set carry and return Darwin errno. Mach traps return a result in `x0` and preserve `x1` and flags. |
| [Dynarmic](https://github.com/x86sim/dynarmic/tree/fb9dfb20684e3b9536238b40b97934e187fb17a2) | The exact gitlink from x86Sim. Live A64-to-x64 translation with shared code, no interpreter tier, no persisted code or AOT. |

## Host changes

Windows uses the existing Dynarmic Windows code allocator. The
[port](../patches/dynarmic-win64.patch) supplies [Windows memory operations](../windows/dynarmic/win_memory.h)
for anonymous translator data, adapts thread-local state and excludes the
Linux-only file cache. The host, supervisor and shared library are native
x64 PE images. MSYS2 supplies compiler packages. The harness checks all
three binaries for accidental imports of the MSYS POSIX runtime.

The fixtures use a finite execution budget. In the pinned fork, using the
optimized host return stack pushes another frame after the cycle counters
have been initialized. The stack-relative counter offsets then point at the
wrong storage. The [counted execution patch](../patches/dynarmic-counted.patch)
keeps a fixed frame when counting cycles. Shared block translation remains
enabled. The regular uncounted x86Sim configuration is unchanged.

## Native Mach IPC

The [Darling gitlink](https://github.com/x86sim/x86sim/tree/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/external)
selects [a86ecda](https://github.com/x86sim/darling/tree/a86ecda8b900d57a9cf2c280c2c93bdfd3c881b6/src/external).
That tree selects [darlingserver abefe84](https://github.com/x86sim/darlingserver/tree/abefe846cf2c1de814ccb4257a9463742299f156).
Win64Sim builds three parts directly from that commit. The remaining
server logic here is a purpose-built subset. It does not compile the
Linux daemon, XNU's IPC implementation or all of libsystem_kernel.

| From the pinned source | Windows and Linux integration |
| --- | --- |
| [RPC generator](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/scripts/generate-rpc-wrappers.py) | [CMake](../cmake/Darling.cmake) generates and builds the client wrappers. [Host hooks](../host/darling/hooks.c) transport typed requests, including the single shared mapping's descriptor index. |
| [RPC ring](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/include/darlingserver/rpc-ring.h) | Each guest thread has a private ring pair. The two peers keep their own cursors. Publication, completion and wait arming use the upstream atomic operations. |
| [Mach queues](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/sq/mach-sq.c) | The [port registry](../host/darling/ports.cpp) uses the actual slot, name table, token queue, head, take, sequence, trailer, close and collection operations. Queue regions and objects behind tokens stay in the supervisor. |

### From a guest call to a reply

1. One `win64sim-server` process owns one session. In single or paired
   mode it starts one or two `arm64host` processes. Each receives a mapping of the same 16 KiB backing
   page and two independent thread channels. Each ARM64 guest sees the page at
   `0x400000000`. The existing sender and receiver start with receive name
   `0x103` and, in a two-task session, send name `0x107` for the other inbox.
2. The [client](../host/darling/client.cpp) checks in and registers the page.
   The [session](../host/darling/session.cpp) checks the PID, initial TID,
   host ABI, phase, request size, descriptor and mapping. The wire header
   identifies the native x64 host. The code in that process is translating
   an ARM64 guest. The JIT validates the guest buffers. The server accepts
   offsets into fixed copy windows and never dereferences remote pointers.
3. A task can allocate receive rights, make a send right, change references,
   query a name, drop a right and receive on a fresh reply port. The
   supported traps are −10, −12, −16, −18, −19, −21, −26, −28, −31, −32, −76 and −77.
   Message headers can use COPY_SEND, MAKE_SEND or MOVE_SEND_ONCE for
   the destination and MAKE_SEND_ONCE for a reply. A successful receive
   translates the reply right into a receiver-local name. Sending a reply
   consumes that name once. Creating the right reserves one of the
   requester's 256 server tokens so that a reply or
   `MACH_NOTIFY_SEND_ONCE` can arrive even under queue pressure. A failed
   send or destruction of the receive port returns the reservation.
4. A deferred receive leaves the other task runnable. Combined calls send
   just once. The server uses a monotonic clock for send and receive
   timeouts. Each port accepts five ordinary messages. A session has a
   20-second test deadline. Checkout is acknowledged over the ring. The OS
   process exit is authoritative for reclaiming names and draining queues.
   Each host leaves one terminal diagnostic in its private mapping. The
   supervisor emits it after exit, so two CRT writers cannot interleave
   the characters of their JIT reports.
5. The [Windows supervisor](../host/darling/process_windows.cpp) uses
   inherited mapping handles, auto-reset events and an explicit handle list.
   A [job assigned at process creation](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-updateprocthreadattribute)
   has [kill-on-close](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects)
   enabled. [Linux](../host/darling/process_posix.cpp) uses mmap, private
   socket pairs, waitpid and a parent-death signal. The two platforms
   execute the same session and rights code.

### What the tests prove

The [original sender](../tests/guest/sender.s) and [receiver](../tests/guest/receiver.s)
check a rejected destination, a shared-memory update, a reply, register
preservation and trailer layout. [rights.c](../tests/guest/rights.c) checks
a fresh name, full and empty queues, FIFO sequence numbers, short buffers,
a separate overwrite destination, timeouts and dead names.
[pressure.c](../tests/guest/pressure.c) fills 51 independent queues while
holding a reply right. It requires the notification to survive, reuses the
released slot and exits with all 256 ordinary messages still queued.

The [Python harness](../tests/prefix.py) starts supervisors and observes
their events, guest traces, final page and exits. It can interrupt a
blocked call or stop one owned child by slot through a test-only pipe.
It cannot supply Mach messages or replies. Two independent sessions use
identical local names and different data. One responder dies holding a
send-once right. The other completes the response and verifies a duplicate
send fails. Another test kills a supervisor while both hosts are waiting
and checks both PIDs terminate.

## Complex messages and memory entries

Milestone 3 keeps the same process, translator, RPC and queue boundaries.
The [message parser](../host/darling/message.h) reads Darwin's 4-byte
packed LP64 descriptors. The host copies the optional out-of-line (OOL)
span from guest data. The supervisor snapshots both the descriptors and
bytes before a blocked send can resume. Neither endpoint follows a pointer
from the other process.

### Rights in transit

The [task](../host/darling/task.h) keeps a reference per descriptor behind
the queue token. Port descriptors support `COPY_SEND`, `MOVE_SEND`,
`MAKE_SEND`, `MOVE_SEND_ONCE` and `MAKE_SEND_ONCE`. The server validates
the entire message and reserves send-once delivery slots before publishing.
It consumes moved names only on success. Normal send rights to the same
object coalesce in the destination namespace. Each send-once right gets
its own name. Dropping a message releases its references and notifies
surviving send-once receivers. A short receive with `MACH_RCV_LARGE` keeps
the message queued. A dead carried port is reported as `MACH_PORT_DEAD`.

### Task messages

The [task port dispatcher](../host/darling/mig.cpp) implements a subset of
the MIG wire interfaces in the pinned Darling server. A guest sends the
request via `mach_msg`. The reply uses the guest's send-once right, the same
queue and the request ID plus 100.

| Interface | IDs | Scope |
| --- | --- | --- |
| [task.defs](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/xnu/osfmk/mach/task.defs) | 3409, 3410 | Get and set special port 4, `TASK_BOOTSTRAP_PORT`. |
| [vm_map.defs](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/xnu/osfmk/mach/vm_map.defs) and [mach_vm.defs](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/xnu/osfmk/mach/mach_vm.defs) | 3825, 4817 | Make a named memory entry from a mapping, a parent entry or fresh storage. |
| [mach_vm_map](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/xnu/osfmk/mach/mach_vm.defs) | 4811 | Map an entry anywhere with zero hint and mask, default inheritance and read-only or read/write access. |

With `--bootstrap`, the supervisor installs a reference to task 0's inbox
in both tasks, following the [special port model](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/src/task.c#L180).
It omits the test-only peer name `0x107`. The [consumer](../tests/guest/consumer.c)
gets the special port and asks the [service](../tests/guest/service.c) for
`echo`. The lookup protocol belongs to the fixture. The service returns
a new send right through a port descriptor. The consumer then sends a
named entry, a 32 KiB OOL snapshot and a send-once acknowledgement right
in one message. Both tasks check that changes to the shared mapping are
visible across processes and changes to the snapshot stay private.
The original page supplies a seed and records results for the test harness.

### Backing storage

The generated Darling RPCs for traps −10 and −12 allocate and deallocate
whole rounded views. The [address space](../host/darling/memory.cpp) follows
[Darling's memory entry rules](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/src/memory.c#L1134)
for 16 KiB guest pages, parent data offsets and narrowed protections.
Shared mappings retain their backing independently of the exporting name,
task and original view. A private map takes an eager copy. Each nonempty
OOL receive gets its own writable copy. Closing the last mapping, queued
reference and named entry releases the storage.

The [native adapter](../host/darling/memory_native.cpp) creates an unnamed
section on Windows. It duplicates a handle into the selected child with
the view's access rights. Linux sends a size-sealed memfd via `SCM_RIGHTS`
on that child's private socket. The child maps the backing, closes the
handle and registers only the granted extent in its own JIT data table.
The JIT validates each guest access. The page offset is applied inside the
view so guest page size can differ from Windows allocation granularity.
These data mappings cannot supply guest instructions.

[Mapping tests](../tests/guest/mapping.c) exercise repeated exports,
subentries, shared and private aliases and access limits. The
[negative fixtures](../tests/guest/fault.c) check stale reads, writes to
read-only data and writes past the end. The [native tests](../tests/complex.cpp)
also cover rollback, capacity exhaustion and destruction of queued rights.
The supervisor reports remaining mappings and backings on exit.

## Service domains

Milestone 4 adds a separate mode. This command uses the executables from
a native build and a 16 KiB test page created by the caller.

```text
win64sim-server [--control] --domain PAGE HOST MANAGER CLIENT JOB
```

Each image runs in a separate `arm64host` process. One prefix owns the
processes, Mach namespaces, queues and storage. The native parent has its
own Mach namespace. No guest receives a peer alias. The parent can start
only the supplied images. At most three guest processes are live at once.

```text
native simhost                manager              client             job
   ← 708 via bootstrap ──────────┤
   ├─ 808 MOVE_RECEIVE ─────────→│
   │                             ├─ install domain ──→│
   │                             │←─ LOOK_UP ────────┤
   │                             ├─ COPY_SEND ──────→│
   │                             │                   ├─ request → service queue
   ├─ first request starts job ──────────────────────────────────────→│
   │                             │←─ CHECK_IN ────────────────────────┤
   │                             ├─ MOVE_RECEIVE ────────────────────→│
   │                             │                   │←─ reply ───────┤
   │                             │                   ├─ next request → queue
   │                             │←─ PORT_DESTROYED ──────────────────┘ exit
   └─ pending work starts a new process after the manager rearms the port
```

### Bootstrap and service lookup

The [native parent](../host/darling/simhost.cpp) follows the iOS path in
[x86Sim's simhost](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/host/simhost/simhost.c#L102).
The [manager](../tests/guest/manager.c) uses its inherited special port for
a header-only request 708. The parent creates a service port, retains a
send right and moves the receive right in reply 808. The manager sets its
own bootstrap port to the received domain port. Only then can the client
and jobs inherit that port. The old two-guest `--bootstrap` fixture has
a different lookup message and cannot perform the handshake.

x86Sim's [guest service test](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/tests/ipclat/ipclat.m#L191)
uses `bootstrap_check_in` and `bootstrap_look_up`. The freestanding
[callers](../tests/guest/bootstrap.h) here use the published launchd
[job.defs](https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/job.defs#L26),
[job_types.defs](https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/job_types.defs)
and [libbootstrap](https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/liblaunch/libbootstrap.c#L96)
as a reference for the following subset. Names are NUL-terminated in
128 bytes. The selectors and flags must be zero.

| Operation | Request / reply | Payload sizes in bytes, including header | Result |
| --- | --- | --- | --- |
| Check in | 402 / 502 | 168 / 64 | Move the declared receive right. The instance UUID is zero. |
| Register | 403 / 503 | 184 / 36 | Retain a copied send right until the endpoint dies. |
| Look up | 404 / 504 | 188 / 40 | Return a copied send right and request an audit trailer. |

The ARM64 manager owns the name table. It declares one echo service and
accepts up to four dynamic names. Tests cover empty names, unknown names,
duplicate registration, unauthorized check-in and a second active check-in.
The server supplies the sender ID in the 52-byte Mach audit trailer.
The trusted fixture plan assigns local IDs 1 to the manager, 2 to the
client and 3 and 4 to successive job processes. Kernel notifications use
zero. Other audit fields are placeholders. These IDs are local to one
prefix and provide no host security boundary.

### Demand and restart

The [supervisor](../host/darling/server.cpp) observes queue readiness
without consuming messages. A pending request on the manager's backed
receive right launches the configured [job](../tests/guest/job.c).
Lookup alone launches nothing. A successful check-in takes that receive
right. The DSQ slot stays in its original server region even after the
creator exits. Only the current receiver has a name that can take messages.
A transfer resets the receive sequence number while retaining the FIFO.
A full destination queue leaves ownership with the sender.

The [notification path](../host/darling/notifications.cpp) uses trap −77,
the generated Darling RPC and the Mach
[notification layouts](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/xnu/osfmk/mach/notify.h).
Like [x86Sim's cross-process notification test](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/tests/arm64/deadname.c),
it exercises receive-right backup and dead-name delivery.

* A job exit or dropped handoff returns the receive right in
  `MACH_NOTIFY_PORT_DESTROYED` (69). The manager receives it under its
  retained name and rearms the one-shot request.
* A dynamic service has no backup. On death its watchers receive
  `MACH_NOTIFY_DEAD_NAME` (72) with one extra dead-name reference.
  Removing a watched name first generates `MACH_NOTIFY_PORT_DELETED` (65).
* The [client](../tests/guest/lookup.c) queues a second request before
  normal or forced exit. It carries a memory entry, a physical copy and a
  reply right. A fresh process must map the entry, distinguish the earlier
  snapshot, update the client's memory and answer the original request.
  The client checks that the managed name is stable and the transient
  registration has disappeared.

The [black-box tests](../tests/verify.py) also terminate an entire prefix
while a second one has the same names and outstanding messages. The test
pipe can stop an owned process or interrupt its wait. The guests perform
the handshake, registration, lookup and job communication themselves.

### Limits

The manager is a freestanding test program. The M4 launch policy supports one
declared job and one restart, without plist loading, a general spawn API,
libxpc, a real `launchd_sim` or compatibility claims for a private simulator
protocol. The supervisor replaces the general event and job scheduler.
The host runs trusted fixtures only. Each task supports two threads and the
prefix has one inherited 16 KiB test page. Each task can map 32 regions of
up to 64 KiB, with 64 live backings per creator. The inline message is
24–236 bytes, aligned to four, plus a format-zero trailer with optional
sequence number or audit information. A receive right can move as the
sole descriptor. Other messages can carry one non-destructive OOL span
of up to 32 KiB. Both accepted copy modes snapshot the bytes. On receive,
[the original copy mode is preserved](https://github.com/x86sim/darlingserver/blob/abefe846cf2c1de814ccb4257a9463742299f156/duct-tape/xnu/osfmk/ipc/ipc_kmsg.c#L5406)
and only virtual copies set the deallocate bit. The [combined fixture](../tests/guest/combined.c)
maps a named entry and receives a physical copy in the same call.
There is no OOL port array, voucher, arbitrary native handle passing,
partial unmap or shared-queue client fast path. Graphics, Tether
integration and an iOS Simulator runtime remain outside this milestone.

## Guest dynamic linking

Milestone 5 follows the [x86Sim prepare and main sequence](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L1986-L2049).
Upstream loads the platform's `dyld_sim`. The [test linker](../tests/dyld/prepare.c)
here is a separate, SDK-free ARM64 program that exercises this boundary.
All code in the diagram below the host runs under Dynarmic.

```text
arm64host + arm64jit
  │ map the executable and usr/lib/dyld_sim
  ├─ call prepare at the slid LC_UNIXTHREAD PC
  │    ├─ walk LC_LOAD_DYLIB in ordinal order
  │    ├─ use the host's open, pread, mmap and close thunks
  │    ├─ follow each dependency and reuse already loaded libraries
  │    ├─ bind and rebase the graph, then publish the image list
  │    └─ run initializers and return the address of main
  │ check the returned address against LC_MAIN
  └─ call main on the same guest thread
       └─ linked.macho → libcalc.dylib → libleaf.dylib
                      └────────────────→ libleaf.dylib (same instance)
```

### Host and guest responsibilities

The [image mapper](../host/arm64jit/macho.cpp) validates thin ARM64
`MH_EXECUTE`, `MH_DYLINKER` and `MH_DYLIB` files. It checks the iOS
Simulator platform, segment and section bounds, command strings, linkedit
ranges and entry points. Fetch is limited to instruction sections,
the linker's helper thunks and the return stub. The original 22 programs
still go directly to `LC_MAIN`.

The executable stays at 0x100000000. The test linker slides to 0x180000000.
LLD links the freestanding prepare code with header padding.
[linker.py](../tests/dyld/linker.py) converts that image to `MH_DYLINKER`
using the linked entry for the PC in `ARM_THREAD_STATE64`. It leaves
instruction bytes and file offsets intact. No build-time step resolves
the application's imports.

[Loader](../host/arm64jit/loader.cpp) builds guest KernelArgs, an empty
environment, a virtual executable path and a guest helper table.
[GuestThread](../host/arm64jit/jit.cpp) passes argc, argv, envp, apple,
the main header, linker header, slide and helper table in x0–x7. The ninth
argument is a pointer to the glue word on the guest stack, following
[x86Sim's call setup](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/jit.cpp#L1076).
The linker returns a 64-bit function address. Main receives the first four
arguments. Both calls share one translation cache and 100,000 ticks.

Milestone 5 introduced the first five [helper slots](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L606-L644)
with the [SVC and return convention](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/boundary.cpp#L36-L39).
The [current layout](#helper-table-and-image-mapping) adds metadata
queries and startup notifications. The guest reads each
library's first 4 KiB through a local descriptor. It requests a private
mapping for `__TEXT`, then fixed mappings at the same slide for its
remaining segments. The host publishes each validated segment only when
the request matches its address, size, protection and file offset.
`write` carries a short diagnostic if prepare fails. These thunks are
disabled before main. Regular guest system calls still use `svc #0x80`.

### Binding and verification

The [ARM64 binding code](../tests/dyld/bind.c) walks
`LC_DYLD_CHAINED_FIXUPS` page starts and
[64-bit pointer chains](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/fixup-chains.h).
Each imported symbol selects a dependency by its one-based library ordinal.
A bounded walk of that image's `LC_DYLD_EXPORTS_TRIE` finds its export.
The guest writes the target address into the chain slot. Rebases translate
local pointers using the image's own slide. The executable then reaches
the library through LLD's ARM64 stubs and global offset table (GOT).

* [linked.macho](../tests/dyld/linked.c) and [libcalc](../tests/dyld/calc.c)
  share the same [leaf library](../tests/dyld/leaf.c). They observe the
  same zero-initialized counter and mutate a value through a rebased
  pointer. Swapping only the leaf changes the exit status from 42 to 55.
* [readonly.macho](../tests/dyld/readonly.s) attempts a store to its GOT.
  The store must fail after prepare.
* [dynjob.macho](../tests/dyld/dynjob.c) verifies fresh library state before
  entering the original M4 service. The [suite](../tests/verify.py) requires
  both clean and forced restarts to process an already queued call.

## Library startup

Milestone 6 extends the same `prepare` entry. Path resolution, two-level
binding, initialization order and calls into the libraries run as ARM64
code in the test linker. The native side supplies bounded file operations,
maps segments and checks phase transitions.

### Helper table and image mapping

The [helper table](../host/arm64jit/loader.h) follows
[x86Sim's v18 layout](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L606-L644).
Slot 0 holds 18. Milestone 6 implemented 12 entries. The
[Milestone 7 runtime](#darwin-runtime-calls) brings the total to 23.
The other 44 are null. The version identifies the layout. Full ABI support remains open.

| Slots | Guest request | Host behavior |
| --- | --- | --- |
| 1–5 | open, close, pread, write, mmap | One local read-only descriptor at a time. Match each exact file or anonymous segment. |
| 6 | munmap | Release pages in a private anonymous mapping from slot 5. |
| 8, 59 | stat, fstat | Return a 144-byte Darwin arm64 stat view with mode, link count and file length. |
| 9 | fcntl F_GETPATH | Read the first variadic argument from the guest stack, following [x86Sim's fcntl convention](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L431-L438). Return the descriptor's virtual path. |
| 14, 15, 16, 60 | vm_allocate, vm_deallocate, vm_protect, vm_copy | Manage private 16 KiB guest pages for the calling task. |
| 22, 23 | mach_port_deallocate, task_self_trap | Release or acquire a send right in this task's namespace. |
| 24, 29 | mach_timebase_info, mach_absolute_time | Return the timebase and the same 24 MHz clock used by the ARM64 counter. |
| 27, 48 | getProcessInfo, task_info | Write the linker's image list and read the published process view. |
| 28 | __error | Return the guest address of this thread's Darwin errno word. Only ENOENT permits a search to continue. |
| 55, 66, 54 | Image list, before initializers, main called | Accept a single ordered startup sequence. Validate each image's guest address and path against the mappings. |

A pure zero-fill `__DATA` segment is allocated anonymously. It consumes
VM space while the following `__LINKEDIT` can start at the same **file**
offset. The host validates the two layouts separately. The guest converts
trie and chain file offsets using the linkedit segment's file and VM bases.

### Search and binding

The [path resolver](../tests/dyld/paths.c) collects each image's
`LC_RPATH` commands before processing its library load commands.
`@executable_path` starts next to the main file and `@loader_path` starts
next to the declaring image. For an `@rpath` name, search the requesting
image's paths in declaration order, then each ancestor's paths. This
follows [dyld's runpath search](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/Loader.cpp).
Application paths stay below `/app`. The additional install names are
[the kernel stub library](#darwin-runtime-calls) and the two
[thread and platform libraries](#thread-specific-data). The fixture
rejects escapes, symlinks, malformed files and incorrect install names.

An absent `LC_LOAD_WEAK_DYLIB` keeps its ordinal. A weak import can bind
to zero when the image or export is missing. A strong import, invalid
ordinal or malformed export traversal fails before any initializer runs.
These are [weak imports](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPFrameworks/Concepts/WeakLinking.html).
There is no weak definition coalescing.

### Initializers and process lifetime

The [initializer code](../tests/dyld/initializers.c) checks the complete
list after binding. `S_INIT_FUNC_OFFSETS` stores 32-bit offsets from the
image header. `S_MOD_INIT_FUNC_POINTERS` holds 64-bit rebased pointers.
[One fixture](../tests/startup/pointers.py) preserves an LLD pointer chain
and changes only the section name and type to exercise that second format.
Every target must be aligned and inside its own image's `__text`.

The guest publishes its loaded images in mapping order. Win64Sim uses
the [image callback](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L552-L555)
as the point to seal `__DATA_CONST`. The next notification enables
initializer code and guest system calls. Constructors run once per image
in dependency-first order with argc, argv, envp, apple and a pointer to
[ProgramVars](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/DyldProcessConfig.h).
The main notification closes that window. The host checks the returned
`LC_MAIN` address before invoking the program on the same guest thread.

```text
startup.macho
├── Modules/libtop.dylib
│   ├── Modules/Parts/libmiddle.dylib → Shared/libbase.dylib
│   └── Shared/libbase.dylib
├── Shared/libbase.dylib
└── Optional/liboption.dylib → Shared/libbase.dylib
```

All four edges to the base use one image. The [application](../tests/startup/startup.c)
records the order in guest memory, checks its arguments and writes one
line from the constructor and one from main. A second middle library in
`Shared` changes the result when the preferred file is absent. The
[early write test](../tests/startup/early.s) faults on the GOT before
main. The service variant checks fresh initialization in each new job
process, including a forced restart with a queued request.

### Supported subset

Each image fits in 4 MiB. As of M10 the fixture supports ten libraries, ten
dependency ordinals and four runpaths per image, paths shorter than
192 bytes, and 32 initializer calls across the process. It requires
matching install names, regular exports or explicit re-exports, uncompressed `DYLD_CHAINED_IMPORT`
records and aligned 64-bit pointers with zero addends. It supports simple
page starts and pointer formats 2 and 6. Cycles, lazy binding,
Apple runtime caches, system frameworks and Apple's full helper ABI are outside
this fixture. There is no iOS app or UI boot.

## Darwin runtime calls

Milestone 7 connects two paths to the same [native handlers](../host/arm64jit/kernel.cpp).

```text
guest dyld_sim during prepare ──→ SyscallHelpers[slot] ──→ svc #slot
                                                              │
guest constructor or main ────→ Mach-O stub → GOT             │
                                 └─ libsystem_kernel export   │
                                     └─ svc #(0x100 + slot) ─┤
                                                              ↓
                                                     GuestThread::CallSVC
                                                        ├─ local pages
                                                        ├─ image info
                                                        ├─ Mach time
                                                        └─ task rights → Darling when supervised
```

[x86Sim builds stub libraries](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L1964-L1969)
from the cache's exports. M10 uses a [fixture cache](#fixture-cache).
For earlier tests LLD builds one
[ARM64 library](../tests/runtime/kernel.S) from an explicit
[12-symbol list](../host/arm64jit/kernel.def) at fixture build time.
Its virtual name is `/usr/lib/system/libsystem_kernel.dylib`. The file
comes from `usr/lib/system` inside the test tree. Every import still goes
through an ordinary load command, two-level ordinal, export trie and
chained fixup.

Each entry uses the [two-instruction boundary](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/boundary.cpp#L36-L39).
The host checks the whole SVC/RET sequence on open and requires the
expected PC, immediate and phase on each call. Library thunks work in
initializers and main. Linker thunks stop working after prepare.
`svc #0x80` retains its independent XNU path. The existing syscall
counter measures these XNU calls only.

### Two views of the image list

The [ARM64 linker](../tests/dyld/process.c) gets writable process info
through slot 27. It uses an anonymous guest mapping for library records
and their paths, fills the version 17 header and publishes the image list.
The host checks addresses and paths against the actual loads and the
notification. Its [task view](../host/arm64jit/dyld_info.cpp) owns a
read-only copy with the executable first and a stable address. This
follows [x86Sim's main-first view](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L502-L525).
An application can read it after the prepare stack has been reused.

For a live self right, [task_info](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/handlers.cpp#L1066-L1082)
accepts `TASK_DYLD_INFO` (17). It writes exactly five 32-bit words for
the address, 368-byte size and 64-bit format. The
[LP64 image layout](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/dyld_images.h)
uses 24-byte records. Unsupported fields, including shared cache and
debugger state, remain zero. A direct fixture has a local self right.
Supervised self acquisition and release use the existing generated RPCs.
A raw task-self trap and a kernel library call share that namespace.

### Private pages and clock

The [private allocator](../host/arm64jit/vm.cpp) provides 64 data pages
of 16 KiB per dynamic process, with no execute permission. It supports
`VM_FLAGS_ANYWHERE` allocations and non-fixed private anonymous mmap.
Ranges are checked across every page before changes take effect.
A maximum protection can only decrease. Copies between private pages
preserve overlapping source bytes. Reused pages are zeroed. The
[server's named memory entries](#backing-storage) remain separate.
Cross-task memory operations, arbitrary file mapping and executable
allocations are outside the private VM subset.

Following [x86Sim's clock setup](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/jit.cpp#L963-L964),
`mach_absolute_time` and the ARM64 counter use a monotonic 24 MHz
clock. The timebase converts ticks to nanoseconds by multiplying by
125/3. Dynarmic's 100,000-tick instruction limit remains independent.

### Runtime checks

* [runtime.macho](../tests/runtime/runtime.c) reads the task snapshot
  in a constructor and again in main, protects and copies pages, and
  compares `CNTVCT_EL0` with surrounding Mach time samples. Its service
  variant repeats the check in both generations of a job.
* The [alternate linker](../tests/runtime/check.c) exercises the helper
  table directly and calls the same prepare implementation. The suite
  substitutes it only in a temporary test tree.
* [guestvm.macho](../tests/runtime/vm.c) exercises a 128 KiB pool, tagged
  allocations, errno and invalid requests. [Fault programs](../tests/runtime/fault.c)
  check stores into protected pages and the snapshot, reads after release
  and calls from an unregistered SVC location.
* The full simulator runtime, the rest of libsystem, the shared cache,
  UIKit and SpringBoard remain outside this milestone.

## Thread-specific data

M8 follows [x86Sim's per-thread TSD](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/jit.cpp#L936-L966)
and [guest accessors](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/handlers.cpp#L1430-L1457).
The [identity program](../tests/threads/identity.c) uses three system
install names in `/usr/lib/system`. The same ARM64 linker binds them
through their Mach-O export tries before invoking the constructor.

| Library | Guest behavior |
| --- | --- |
| `libsystem_kernel.dylib` | `__error` returns the address of the calling thread's errno word. |
| `libsystem_platform.dylib` | Move, fill and compare check complete guest ranges before touching memory. Overlapping moves have memmove semantics. |
| `libsystem_pthread.dylib` | ARM64 reads thread identity and TSD directly. Key creation, deletion and stack bounds queries use native calls. |

The [stub lists](../host/arm64jit/system.def) use separate SVC ranges
from the v18 helper table. A native entry must match the declared system
image, instruction address, immediate, return instruction and execution
phase. The pthread image also contains [ordinary ARM64 functions](../tests/threads/system.S)
after the checked entries. No native call is registered for those addresses.

`TPIDRRO_EL0` points at 768 guest slots. Slot 0 contains the thread
identity, slot 1 the guest errno address and slot 766 the main-thread
marker. Win64Sim reserves 32 dynamic keys starting at 256. The test ABI
adds two generation arrays after the last slot. A key has an odd process
generation while live. A thread can only retrieve a value it set in that
generation. Deleting and reusing a key leaves the new value empty.
Only the dynamic slots, local generations and errno word accept writes.
The host uses [explicit guest ranges](../host/arm64jit/tsd.h) and exposes
no Windows TLS pointer.

The constructor and main share a thread. Each new process initializes its own
key table. The tests corrupt a direct ARM64 accessor, change thunk pairs,
move a library out of the system namespace, and exercise invalid pointers
and keys. These are independent of the [M7 kernel tests](#runtime-checks).

## Concurrent guest threads

Win64Sim follows [x86Sim's shared translation setup](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/jit.cpp#L842-L851)
and [native thread startup](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/handlers.cpp#L185).
One [GuestProcess](../host/arm64jit/a64.h) owns two Dynarmic monitor
slots and one shared translation cache. A callback embedded in shared
machine code selects its active guest CPU through native TLS. Each CPU
owns a JIT, register state, 64 KiB stack and TSD. The guest memory
callbacks synchronize access to both stacks and shared data. Exclusive
stores compare the reserved bytes under the same lock. The pinned fork
expects direct memory access for shared exclusive instructions. A
[build-only patch](../patches/dynarmic-monitor.patch) derives the
running CPU's reservation index from its monitor pointers in JIT state
and passes it to the checked callbacks. Both threads test byte, halfword,
word, doubleword and pair operations. A shared task
right can be used from either thread.

[Thread creation and joining](../host/arm64jit/threads.cpp) accept default
attributes after prepare. A join returns all 64 bits from the ARM64 start
routine or `pthread_exit`. Each replacement gets a new TSD address and
cleared stack. A deleted key cannot dispatch a destructor for a later
generation. The guest's [destructor](../tests/threads/concurrent.c)
runs with its value cleared and can reassign it on each of four passes.
The fixture allows one joinable worker at a time, at most 64 creations,
32 explicitly initialized mutexes, and a three-second mutex wait limit.
Detached workers, custom attributes and initial-thread `pthread_exit`
are unsupported.

Both lanes have independent [Darling rings](../host/darling/lane.h),
bounded copy windows and OS wakeups. Windows inherits two pairs of
auto-reset events. POSIX uses two socket pairs. The supervisor checks
the main PID and TID at launch. The auxiliary lane binds a distinct
native TID on checkin. Subsequent requests retain that identity until
checkout. Reuse preserves the consumed sequence numbers. VM views
belong to the task. The client rechecks copy ranges under the memory
lock and releases that lock during each RPC wait.

[The supervised guest](../tests/threads/threadrpc.c) blocks both native
threads on different receive rights. Interrupting the first leaves the
second asleep. The first uses task-self and sends to the second before
joining. Another case exits without sending. Main checkout then interrupts
the pending worker call, joins the worker and releases both lanes. Tests
also terminate the task and the supervisor during the two waits and
verify that no live host outlasts the prefix.

## Fixture cache

The [fixture generator](../tests/cache/pack.py) packs six independent
Mach-O dylibs built from this repository. It retains their load commands,
two-level export tries and chained fixups. Three libraries contain normal
guest code. The three system placeholders hold `BRK; RET` pairs in every
native slot and retain the ARM64 TSD accessors. This file has its own
`Win64SimCache001` magic and a 16 KiB table page. Its image records use
the address and path offsets read by [x86Sim](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L218-L256).
Its page-aligned extents contain complete fixture files. It cannot
describe Apple's split caches or their slide data.

[Startup](../host/arm64jit/cache.cpp) follows the
[x86Sim placeholder sequence](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L1964-L1975).
Before guest execution the host validates sizes, contiguous extents,
unique paths, mapping protections, image records and Mach-O segments.
For the three system placeholders it traverses the export trie to locate
each supported function, checks its declared slot and emits `SVC; RET`
into private image storage. The fixed addresses follow [x86Sim's stub
slots](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/a64.h#L361).
Other images use the cache window beginning at `0x1c0000000`. A cache
member takes precedence over a loose dylib at the same path. The file
itself is never writable through a guest address.

The ARM64 linker opens virtual image descriptors through the existing
v18 helpers and maps each segment with its own protections. It follows
[explicit export-trie re-exports](../tests/dyld/bind.c) through the
corresponding `LC_REEXPORT_DYLIB` ordinal. This subset handles a named
terminal including the same-name form and rejects a malformed name,
missing dependency or out-of-range ordinal. The walk has the same bound
as the dependency graph. All strong bindings and initializers are
validated before guest constructors run.

[The test application](../tests/cache/main.c) consumes the read-only
task snapshot and checks the three generated stub addresses, the
three cache members and the main executable. The two provider versions
differ in exactly one re-export ordinal. Missing strong imports or corrupt
cache metadata must leave stdout empty, including the constructor marker.

## Per-device services

`win64sim-server [--control] --device ROOT HOST GUESTS` runs an isolated
service experiment. Each root has one preallocated, private 16 KiB
`service.page`. Its first word is the test input. A second supervisor
cannot open the same page for writing while it is in use. Windows enforces
this through file sharing flags and POSIX through a nonblocking exclusive
lock. The supervisor rejects a linked page and checks for all four
declared programs before it starts a guest.

As in [x86Sim's simhost startup](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/docs/ARCHITECTURE.md#L219-L240),
the native parent transfers the domain receive right in the 708/808
exchange. The [guest manager](../tests/guest/manager.c) creates two
backed service ports in declaration order before publishing its domain.
The host captures the port names at that point. Each queued request
selects the corresponding job without being removed by the supervisor.
The service names and bootstrap replies stay in ARM64.

| Guest | Local audit PID | Work |
| --- | --- | --- |
| Manager | 1 | Registration, lookup, owner validation and rearming returned receive rights |
| [Client](../tests/device/client.c) | 2 | Look up both names, exercise both services and enqueue a request before the first job exits |
| [Echo job](../tests/device/service.c) | 3, then 5 | Add 13 |
| [Scale job](../tests/device/service.c) | 4, then 6 | Multiply by 3 |

The two jobs are different Mach-O executables. Each may restart once.
The manager refuses a job's checkin for the other service even when that
service has no running owner. A lookup alone launches neither job.
The first job returns a send-once right that lets the client defer its
exit until the second job has run. On normal exit or forced loss, the
backup notification carries the original receive right back to the
manager. Its rearmed queue starts the replacement with the outstanding
reply right intact. The client checks the answer and audit PID at
each step, including when the order is reversed.

In control mode `shutdown` stops only the processes in this supervisor's
device. It disables further launches and revokes the manager's bootstrap
before releasing the remaining rights. [Tests](../tests/verify.py) keep
a second namespace with both names running through the shutdown, then
exercise a restart on the surviving device. The same test checks that
no process outlives the stopped device. The 20-second limit applies to
this finite service experiment. The test manager is independent of Apple
software and does not implement the complete launchd protocol.

## Fixture bundles and CLI

The public commands follow the [x86Sim launcher](https://github.com/x86sim/x86sim/tree/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/tools/launcher)
and the schema 1 [device and app lists](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/docs/JSON.md#phones).
Win64Sim implements the fields used for fixture selection and app control.
It omits simulator resource accounting and has no fleet limits. An off device
omits the optional `input` field. Running devices report `ready`,
`none: no foreground guest` or `down: frame unavailable`. The check validates the current
frame header, producer, slot and sequence without requesting or copying
pixels. A client must still validate the selected device, boot, frame and
capabilities before sending a command.

Win64Sim uses a private home and an explicit `fixture` identity. Both
`home` and `iosHome` in the inventory stay false. Neither `start` nor a
successful app launch enables `wait home`. There is no Apple service,
runtime or application in this path.

Each creation returns a fresh absolute path. The lowercase folder name,
random generation, full path and native directory identities of both
directories are checked before each operation. An OS file lock serializes
CLI clients in a home. A separate non-inherited lifetime lock on the device
prevents competing supervisors. Commands use a bounded shared mailbox with
a boot identifier and release/acquire sequencing. No command accepts a
target PID. The CLI supports trusted, local paths representable in the native
toolchain's encoding. Files and directories must be under the user's control.
It rejects reparse points, linked device files and unrecognized contents
during deletion. This protects against stale selection and accidental changes.
It is unsafe to give other users write access to a kit or device directory.

The [supervisor](../host/launcher/device.cpp) starts the ARM64 manager and
waits for simhost 708/808 and two declared service ports. Installing checks a
bundle against the two known `Info.plist` and executable pairs. Copying to a
staging directory, verifying again and renaming keeps partial installs out
of the list. Remove the installed version before installing another one.
The app inherits its bootstrap right, registers with the manager and answers
a fresh challenge using a version compiled into the ARM64 executable. Only
then can the launcher report its PID, version and proof. A blocked Mach
receive parks the app. Termination wakes it, waits for its acknowledgment
and the manager's dead-name notification, and verifies that both tasks
and all Mach resources were released. The device supervisor stays alive
and starts another manager for the next app. Stopping an idle device wakes
its manager for an explicit checkout.

`Execution.test_cli_two_versions` runs both builds in separate devices.
`Execution.test_cli_stale_identity` replaces a directory with an exact copy
and verifies rejection. `Execution.test_cli_concurrent_start` exercises
two independent clients competing for the same device.

## Frame ring and viewer

The app renders its own BGRA pixels in ARM64 code. The only new JIT mapping
is the pixel area of the three shared slots, starting at `0x410000000`.
The header is outside the guest range. Each return from an interrupted
Mach event wait gives this display process a bounded four million ticks to
redraw. Other executables retain their original budget. The initial
handshake and every input wait for an acknowledged presentation.

The file `frame.ring` uses the [x86Sim simfb](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/host/simfb/simfb.c)
SFBR v3 layout. The header consumes 4096 bytes. Three page-rounded
slots contain 320 × 560 BGRA pixels at 1280 bytes per row. The supervisor
clears the next slot's sequence before waking the guest. After the guest
draws and blocks again, the supervisor records the producer, dimensions
and wall time, then publishes the slot sequence, latest index and global
sequence with release stores. The reader validates the expected producer
and dimensions, copies the plane and checks both sequences again. Each
capture updates `want_ns`. The fixture only draws on input and uses no
continuous refresh, futex wakeup, GPU or IOSurface.

`view` runs a dedicated Win32 reader in the foreground of its own command.
The CLI continues working in another process. An OS file lock and an
expiring heartbeat identify the current reader. The reader consumes SFBR,
blits a top-down DIB and forwards a completed mouse click to the selected
app, guarded by boot and launch identity. `view status --json` fails if
the viewer disconnects. Captures and accessibility queries are independent
readers and fail when the app has no complete, current frame.

A blocking receive without a Mach timeout stays parked until its message,
an explicit interruption or loss of the supervisor. Other RPCs retain
their transport deadline. On return from the event wait the guest yields
to the JIT dispatcher, which charges the finished run before assigning the
next frame's ticks. Hosted CI leaves both an app and a separate idle
manager untouched for 32 seconds before checking a new input and frame.

The guest [input and accessibility exchange](../host/simfb/protocol.h) is
a bounded fixture protocol. The same ARM64 hit boxes control both
interaction and the schema 1 accessibility tree. No system HID, UIKit or
platform accessibility service is involved. `Execution.test_screen_win32_viewers`
opens two hidden native windows on Windows, checks the window PID before
each posted mouse message and verifies the updated GDI pixel, screenshot
and accessibility response. The Linux branch checks that the Win32 viewer
is unavailable. `Execution.test_screen_wrap_and_isolation` compares each
PNG channel to the ring and decodes the LCD after multiple wraps.

## Self-relocating loader

The [v18 table](../host/arm64jit/helpers.def) describes each slot in
[x86Sim's helper order](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L606-L644).
See also Apple's public [dyld syscall interface](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldSyscallInterface.h).
The host constructs both the thunk table and `runtime inspect --json` from
this definition. Each of the 31 implemented slots exposes a narrow fixture
operation. The other 36 entries are null. The probe checks the actual
addresses for presence, independently of the CLI report.

| New helper slots | Supported behavior |
| --- | --- |
| 7 | Advice 0 through 3 for resident, readable private pages. Invalid advice, alignment and released memory fail. |
| 12, 13 | Virtual `/app` working directory and checked canonical library paths in caller storage. |
| 25, 26 | Serialized aligned pointer compare-and-swap and memory barrier. |
| 37 | Current host process ID. |
| 61 | An empty list of registered external dyld monitors. |
| 67 | Read-only 32-bit `hw.cputype`, `hw.cpusubtype` and `hw.optional.arm64` values for the guest. |

The source-built [ARM64 entry](../tests/runtime/bootstrap.c) receives the
nine prepare arguments used in [x86Sim](https://github.com/x86sim/x86sim/blob/745e0d4ab9d941dfe656003030605ce4ffd7a4ae/linux/arm64jit/host.cpp#L2037-L2049).
Its `MH_DYLINKER` has `LC_UNIXTHREAD`, a nonzero slide and two local chained
fixups, one each in `__DATA_CONST` and `__DATA`. LLD emits an executable.
The [converter](../tests/dyld/linker.py) removes the page-zero entry from
the load commands and chain indices. The guest resolves both pointers and
checks zero-filled state before preparing the executable. Code and linkedit
remain read-only. Publishing the images closes the write window for the
linker's data. A linker with imports, constructors or executable stubs is
outside this bootstrap path.

The full probe runs the same console binary as M7. Another case exercises
the seven-image M10 graph with the new linker. Two negative probes delimit
the current support.

* A synthetic `dyld_v1 ` cache marker fails before image traversal with
  exit 65. The only accepted cache remains `Win64SimCache001`.
* The gap linker asks for slot 64 (`getattrlist`). It reports the missing
  call with exit 70 and produces no constructor output.

These are reproducible fixture failures. They do not establish the first
failure of any particular Apple release. No authorized Apple runtime or
OS version was used in the experiment. Real M14 remains open until that
runtime's own loader reaches the console program on an authorized host.

## Fixture boot

The optional `FixturePhone` model runs four SDK-free guest processes from
`Runtime/full`. Every one uses the self-relocating test linker and an imported
kernel entry point. The default `Counter` model keeps its original behavior.

1. SimHost hands a receive right to the ARM64 service manager with messages
   708 and 808. The manager installs two backed queues and publishes its domain.
2. Home inherits this domain, registers a lifetime port and looks up two names.
   The supervisor starts each job on the first queued message. The manager
   verifies the sender of each check-in before transferring the receive right.
3. Home sends a challenge through Echo and Scale. It checks each reply, including
   the Mach audit identity. The guest paints the result as eight hex digits
   into the next SFBR plane and exposes it in the accessibility tree.
4. `wait fixture` requests another round trip. The supervisor checks the
   arithmetic, tree and parked processes. The CLI verifies the same boot, a
   new frame sequence, the producer PID and a readable snapshot. Tests decode
   the digits independently from the PNG and compare all pixels with the plane.
5. On stop, Home sends a final request to each job. The manager observes both
   receive-right returns and the death notification for Home. The supervisor
   waits for checked-out exits and requires zero outstanding Mach resources.

The upper 8 KiB of the fixture page belongs to Home. The manager and application
use the lower half. The frame ring remains a separate mapping for each device.
The command fails if a service or the linker is missing. The fixtures implement
neither launchd_sim nor SpringBoard. No fixture satisfies `wait home`.

## Application lifecycle

The application bundle and simulator root have different jobs. The native
launcher passes the validated executable, frame ring and fixture root as
separate arguments. The guest linker and system stubs come from the runtime
root. Guest paths under `/app` resolve inside the installed bundle. The loader
tests place a library only in the runtime and require the app lookup to fail.
Both versions of Counter import `task_self_trap` from the kernel fixture.

On `FixturePhone`, Home keeps its original registration while the foreground
app inherits the same bootstrap domain under a different name. Only the active
process receives input and a writable frame slot. These are cooperating test
programs that share memory. This is not an isolation boundary for untrusted
code. The foreground changes without reopening the viewer. Clicks on a stale
frame are discarded.

The ARM64 app tests the touch point, manages focus, edits its label, paints
and publishes a matching tree. Text requires a focused field with enough
room. The CLI accepts `type TEXT --after none`. The Windows reader routes
supported `WM_CHAR` values through the same command. No system clipboard or
global input is needed. A fixed 20-byte document stores the count and label.
Only a clean app exit saves it. Reopening restores the document without focus.

The supervisor waits for the app to check out and the service manager to
consume its dead-name notification. Reuse requires empty queues, no backed
receive slots, no outstanding rights and no mappings. New launches keep the
queue epochs and the next Mach name. Each receives a new RPC lane, child
process and local handles. The tests also exercise a cold restart, invalid
documents, stale focus, repeated launch, uninstall and two independent devices.

## Local fixture leases

This is a local lifecycle test for a Windows device router. It is deliberately
limited to the `fixture` platform. It does not expose a remote service, register
an iOS device or implement the real iOS home check.

### Owning a booking

Launch `win64sim lease fixture SLOT SECONDS` with stdin connected to a pipe.
Keep the write end open. Use a private `WIN64SIM_HOME` shared by the worker and
its commands. Slots use 1–32 lowercase ASCII letters, digits, dashes or
underscores. The lifetime is 1–3600 seconds from readiness.

The first line on stdout is a schema 1 JSON object. Accept it only when
`event` is `ready` and `platform` is `fixture`. The `id` is a reusable inventory
name. Store `generation` and `path` together for the current client. The
generation identifies this particular boot and directory. It is not a security
credential. Only trusted local processes should have access to the registry.

The worker records a reservation before provisioning, creates a fresh device
and pins the registry, reservation, generation directory and device directory.
Windows uses volume and file identifiers from open handles that exclude
reparse points and disallow delete sharing. The POSIX test implementation
compares device and inode numbers against open directory descriptors. The
supervisor lives in the worker. The Windows job handle closes with that process.
Home must deliver a second, different frame and a fresh verified service reply
before the worker returns a device.

### Sending commands

For each operation launch another process with
`win64sim --lease GENERATION --phone ABSOLUTE_PATH COMMAND`. Supply arguments
separately. The registry gate serializes validation and dispatch. A device from
a different slot, a reused name, a stale generation, an expired booking or
a missing owner fails the check.

| Command | Result |
| --- | --- |
| `status --json`, `listapps --json`, `snapshot --json` | Device state, app inventory or the current foreground accessibility tree |
| `screenshot -` | Raw PNG bytes on stdout, copied before releasing the registry gate and encoded afterward |
| `install 1` or `install 2` | One of the two trusted fixture bundles in this kit |
| `launch org.win64sim.counter`, `terminate org.win64sim.counter`, `uninstall org.win64sim.counter` | Normal application lifecycle |
| `tap X,Y --after none` or `type TEXT --after none` | The committed frame sequence and foreground state |

The worker alone controls boot and shutdown. Ordinary device commands cannot
control a leased device. A slow PNG reader cannot block expiry. The tests
exercise both foreground apps simultaneously with distinct labels and counts.

### Retiring a booking

Close the pipe, send a control byte or let the lifetime expire. Wait for
a schema 1 `released` event with the same generation and a successful exit.
The worker closes the guest domain, waits for the supervisor and checks that
the device, generation folder and inventory entry have disappeared. Only then
can it remove the reservation and allow another booking.

On a failed boot, changed identity, worker crash or incomplete deletion the
worker cannot confirm retirement. A retained `hold-lease-SLOT` directory
keeps the slot unavailable. Preserve the evidence for manual inspection. The
worker never resolves an ambiguous path by deleting everything underneath it.
