# NexRT

A small C++20/23/26 RTOS with static boot allocation, preemptive priorities, optional
round-robin time slicing, sleep/yield/exit, runtime priority updates, and thread
snapshots with CPU residency counters. Inline assembly handles CSR operations;
a small `.S` boundary preserves all registers during preemption.

For two-core simulation, configure a fresh Ninja build with
`-DRTOS_TARGET_ID=qemu-virt-dual`. SMP uses interrupt-assisted handoff by
default. To update an existing build with a cached OFF setting, reconfigure
with `-DRTOS_SMP_PARK:STRING=AUTO`. See [dual-core setup and verification](docs/multicore.rst)
for the toolchain, application entry point and current limits.

For single-CPU Cortex-M3 MPU and RV32 PMP examples use
`-DRTOS_TARGET_ID=qemu-protection`. The [protection and lifecycle guide](docs/protection.rst)
covers user tasks, generation-checked ThreadPool restart, indexed notifications,
stream triggers and ordered initialization.

See [additional services](docs/services.rst) for PollSet, PoolQueue, interrupt
routing, priority ceilings, preemption locks and static job restart.

Use the [dual-profile I/O soak runner](docs/services.rst#dual-profile-io-soak)
to share a QEMU concurrency limit across protected and privileged builds.
It records every batch and checks the guest images before and after the run.

## Start small

To resume on another computer, follow [the Git setup instructions](GIT-START-HERE.txt)
and use [the complete restart prompt](OPTIPLEX-RESTART-PROMPT.txt). The Git route
includes exact published revisions for the optional RTL dependencies.

Build the complete [minimal application](docs/minimal-application.rst) with the
`nano` preset: static thread/stack storage, required timer clock, build commands,
output files and memory inspection.
Open the generated [How it works HTML guide](site/how-it-works.html) for the
overview, application and driver patterns, and annotated assembly. Its source
listings and memory figures are inserted by the native C# Workbench.

Use [the short application guide](docs/simple-start.rst): one include, a typed
queue for values, a transaction lock for shared hardware, and queued printf.
Events, semaphores and atomic words are available when the application needs them.
No service is added to the nano image by reading or including the guide.

## Build

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host
cmake --preset riscue
cmake --build --preset riscue
cmake --preset arm-stress-mpu
cmake --build --preset arm-stress-mpu --target demo arm_stress
```

CMake 3.22+, Ninja, .NET 10 SDK, and a C++20 or newer compiler are required.
Use `-DRTOS_CXX_STANDARD=20`, `23`, or `26` for a fixed dialect.
AUTO prefers C++26 when the compiler accepts it and falls back to C++20.
Standalone QEMU matrices default to C++20. See [portability and isolation](docs/portable.rst). Custom tooling uses C#
with generated XML documentation (XDoc). Python is confined to the Sphinx
documentation dependency and its minimal configuration. The `minimal` preset tests
optional feature removal. The firmware build runs an allocator-symbol audit;
the linker rejects runtime C++ constructors. Kernel storage cannot grow after
boot. Application objects, stacks, arguments, and names must remain alive.

## Manual

The detailed Sphinx user manual is in [docs/index.rst](docs/index.rst). It covers
boot, APIs and errors, configuration, CPU usage calculation, memory ownership,
RISCue assembly/ABI, driver inventory, Ethernet integration, requirements and
verification, and five engineering review iterations.
The [C++ source reference](docs/source-reference.rst) includes annotated headers;
the [assembly walkthrough](docs/assembly-port.rst) documents every startup/context
instruction and the saved-frame ABI.

```sh
python3 -m venv build/docs-venv
build/docs-venv/bin/python -m pip install -r docs/requirements.txt
build/docs-venv/bin/python -m sphinx -n -W --keep-going -b html docs build/manual/html
```

The optional Ethernet library provides a fixed-buffer interface for existing
MAC and protocol code. Board MAC/PHY drivers and TCP/IP integration remain
application/board work. No heap is used by the kernel or adapter; third-party
buffer ownership still needs its own audit.

Host tests and successful cross-builds do not establish interrupt correctness
on RTL or certification. The manual lists the pending target verification gates.

## Modular configuration and targets

Select a board/CPU and independent feature profile using the C# configurator:

```sh
cmake --preset host
cmake --build --preset host --target configure_tool
build/host/native-tools/NexRT.Configure/NexRT.Configure list .
build/host/native-tools/NexRT.Configure/NexRT.Configure generate . riscue minimal build/config/minimal.cmake
cmake --preset riscue -C build/config/minimal.cmake
```

See [platforms and multiprocessing roadmap](docs/platforms.rst). Firmware ports include RISCue RV32IM and MPS2 Cortex-M3.
[Dual-core QEMU builds](docs/multicore.rst) exercise both AMP and SMP on
Arm Cortex-A53 and RV32IMA. Optional modules include the RTL scheduler,
JournalFs, ELF32 loading and Cameo.Embed. VORAGO, AMD/Xilinx ARM, MicroBlaze and Tang Nano
9K entries are researched planned/provisional profiles; firmware generation
fails explicitly until each port and BSP exists.
Tang and classic MicroBlaze hardware handoff templates and compiler/BSP work
packages are in [port bring-up](docs/port-bringup.rst). The native `board-check`
command validates supplied inputs; it does not turn an incomplete port into
firmware support. VORAGO M0/M4 profiles likewise still need their ARM port/BSP.

## Static communication and queued printf

Enable `RTOS_SYNC` for typed queues, events, counting semaphores,
priority-inheriting mutexes and single-hart atomic words. Add `RTOS_LOGGING`
for a bounded `console.printf` interface and serialized, budgeted output.
Both are off in nano. The RV32 `Logger<8,64>` object occupies 720 bytes,
including its queue, pending record and controls; producer formatting uses
existing thread stack space. It does not override libc `printf`.

```sh
cmake --preset logging -DRISCV_TOOLCHAIN_PREFIX=/path/to/riscv64-unknown-elf-
cmake --build --preset logging
```

The logging example uses a counting sink, not a physical UART driver.
See [the synchronization manual](docs/synchronization.rst) and
[100 implementation steps](docs/sync-iterations.rst). Host checks and RV32
cross-links pass; external peripheral interrupts and board qualification remain
outstanding. Single-hart atomic words remain local to their port. See the multicore guide for SMP scope.
