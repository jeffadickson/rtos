Dual-core simulation and review
===============================

Use a fresh build directory in WSL from the repository root. CMake needs
Clang++, LLD, llvm-objcopy, riscv64-unknown-elf-gcc with RV32IM ILP32 libgcc,
qemu-system-aarch64 and qemu-system-riscv32 on PATH.

.. code-block:: bash

   test -f CMakeLists.txt && test -d ports/multicore || exit 1
   out=$(mktemp -d) || exit 1
   test -d "$out" || exit 1
   cmake -S . -B "$out/dual" -G Ninja -DRTOS_TARGET_ID=qemu-virt-dual -DRTOS_CPU_COUNT=2
   test -d "$out/dual" || exit 1
   cmake --build "$out/dual" -j4
   ctest --test-dir "$out/dual" -j4 --repeat until-fail:100 --output-on-failure

The default builds arm-amp, arm-smp, rv-amp and rv-smp. Select one mode
with ``-DRTOS_MULTIPROCESSING=amp`` or ``-DRTOS_MULTIPROCESSING=smp``.
Set ``app`` to an absolute source path defining the C-linkage entry
``void multicore_main(unsigned cpu)``. Returning halts that CPU. CTest
expects the example's UART marker within ten seconds.

Boot and ownership
------------------

* Arm virt runs Cortex-A53 in AArch64 EL1h with PSCI CPU_ON via HVC,
  GICv2 SGI 1 and physical timer PPI 30. The 272-byte frame saves x0..x30,
  ELR and SPSR. TPIDR_EL1 holds the trap stack top.
* RV32IMA virt uses machine mode, mhartid 0 and 1, the 144-byte RAM frame,
  per-hart mscratch, 10 MHz mtime, separate compares and CLINT MSIP.
  The A extension is required in SMP.
* Both reserve 8 KiB each for boot and trap stacks per CPU. Execution is
  privileged, integer-only, coherent RAM, no TLS. QEMU loads initialized
  data at linked addresses. Flash boot must copy data first. Prefer
  constinit. The linker rejects dynamic initialization.

.. list-table:: Physical bases
   :header-rows: 1

   * - Target
     - Primary
     - AMP peer
     - Shared page
   * - Arm
     - 0x40080000
     - 0x41000000
     - 0x42000000
   * - RV32
     - 0x80000000
     - 0x81000000
     - 0x82000000

AMP boots two ELFs with independent registries, objects, timers and stacks.
Arm boots the primary's raw binary. QEMU loads the peer ELF. Each private
image is bounded to 8 MiB. CPU 0 clears the 4096-byte mailbox reservation's
used extent before releasing CPU 1. Use zero-initialized, ABI-identical
storage in ``.mailbox`` and one single-producer/single-consumer AmpChannel
per direction. Never share private pointers or kernel IPC between images.
Empty mailboxes are checked once per tick. Hardware isolation, independent
reset generations and bounded peer startup remain open under NXR-110.

SMP uses one image. CPU 0 creates threads, optionally sets boot affinity
via ``set_affinity(thread, mask)`` with 1, 2 or 3 and calls start.
CPU 1 calls start_secondary. Both register their own hooks before joining.
A FIFO ticket lock serializes decisions with local IRQs masked. Nesting
travels with a suspended thread. A trap reserves the next thread before
releasing the gate. A shared deadline advances each logical tick once.
The highest-priority eligible task wins locally. A higher-priority
candidate for the peer triggers an IPI. Equal peers rotate on yield or
configured time slices. Re-read cpu_id after preemption. Snapshots mark
both running tasks and include local idle. Peer runtime may lag until
its next accounting event. Remote live stack scans are refused.

Simulation excludes flight, hardware scheduling, protection and tickless
idle. General peripheral routing on virt, noncoherent caches, CPU hotplug,
heterogeneous cores, board qualification and worst-case latency remain open
under NXR-109. Selection and wait scans remain linear. The separate MPS2
port accepts NVIC inputs 0..31 at priority 0x80. RISCue has one machine
input. Device acknowledgement belongs to the handler.

Review decisions
----------------

Reusing the scheduler, RV32 frame and AmpChannel preserves static lifecycle,
wait queues and existing tests. Zephyr SMP is a useful reference for IPIs
and locking. Replacing NexRT with it would change APIs, board builds and
evidence. No RTOS dependency was added. References include
`Zephyr SMP <https://docs.zephyrproject.org/latest/kernel/services/smp/smp.html>`_,
`Arm virt <https://www.qemu.org/docs/master/system/arm/virt.html>`_,
`RISC-V virt <https://www.qemu.org/docs/master/system/riscv/virt.html>`_
and the `ELF psABI <https://riscv-non-isa.github.io/riscv-elf-psabi-doc/>`_.

* The mutex ceiling survives inheritance recomputation and base-priority
  updates. Pools and buffers deliver before waking. abort_wait cancels IPC
  with Result::cancelled. Sleeping calls retain their boolean API.
* WorkQueue.run_one(timeout) uses FIFO among eligible jobs. Legacy
  poll_one(now, timeout) ignores the sampled tick. RateMonotonicPeriod.wait
  measures work excluding sleep but including preemption. EpochClock and
  watchdog observations must be within half a wrap. Late periodic firings
  coalesce. Topic callbacks run unlocked. Keep contexts alive through all
  in-flight calls. Hardware pet callbacks run masked and must be brief.
* The flight example binds dispatch and IRQ hooks to TraceRing and fatal
  stops to HealthManager. JournalFs reserves 11 bytes of mount scratch per
  block plus alignment in each instance. Allocate large objects statically.
  Dispatch checks four guard words. Expected requires trivially copyable
  alternatives. RV32 PC-relative pairs must occupy the same RELA table.
* Hardware expiry clears notification waits. A hardware wake cancels
  pending IPC and the budget callback reads the hardware slice. These paths
  were compile-checked. RTL/model tests do not execute the firmware against
  that peripheral. See :doc:`hardware-scheduler` for the rejected banked
  trap and M-mode PMP options.
* Retain C++26 and boot sealing. ThreadPool and restart need generation
  handles, stack quiescence, state scrub and hardware reset semantics.
  Use pre-created workers for transient jobs. PollSet, slab queues, ordered
  subsystem initialization, user mode, preemption locks, indexed notifications,
  generic PLIC/CLIC support and stream trigger levels remain proposals.

Verification
------------

Implementation revisions 3cccde8, 1e16da3 and 3f72dc2 on base 3ce6bd3.
Ubuntu 24.04 WSL, CMake 3.28.3, Ninja 1.11.1, Clang/LLD
19.1.1, QEMU 8.2.2, Verilator 5.020, .NET SDK 10.0.402. Managed tools
were used after Native AOT restore flagged NU1903 for ILCompiler 10.0.13.

.. code-block:: bash

   test -d "$out" && test -d requirements || exit 1
   cmake -S . -B "$out/host" -G Ninja -DCMAKE_CXX_COMPILER=clang++-19 \
     -DRTOS_NATIVE_TOOLS=OFF -DCMAKE_CXX_FLAGS="-fprofile-instr-generate -fcoverage-mapping"
   test -d "$out/host" || exit 1
   cmake --build "$out/host" -j5
   LLVM_PROFILE_FILE="$out/%m.profraw" ctest --test-dir "$out/host" -j4 --output-on-failure
   uv tool run strictdoc export --no-parallelization --formats html \
     --output-dir "$out/sdoc" requirements/nexrt.sdoc requirements/multicore.sdoc
   test -d "$out/dual/ports/multicore" || exit 1
   for elf in "$out"/dual/ports/multicore/*.elf; do
     dotnet "$out/host/managed-tools/Rtos.Tools/Rtos.Tools.dll" audit --nm /usr/bin/llvm-nm-19 --elf "$elf" || exit 1
   done

* Host suite 51 passed, zero failed or skipped. SMP selection checked
  20,000 randomized registries (seed 0x4E585254). Parser and storage
  fuzzers used seed 0x20261129, 400 parser iterations per main family,
  160 storage campaigns and 400 raw iterations. No counterexample remained.
* All four dual-CPU tests passed 100 repetitions each. AMP checked 32
  request/reply pairs. SMP required both CPUs, affinity, IPI delivery,
  notification, live migration, timer progress and 900 protected increments.
  All six dual-CPU ELFs, RV32 flight and MPS2 stress passed allocator and
  initializer audits. Invalid CPU count, mode and flight settings failed
  configuration. No physical boards were exercised.
* MPS2 stress used 1,000 rounds and stack watermarking. QEMU icount shifts
  3, 4 and 5 passed two software-pended NVIC inputs, register and mask
  checks, 2,000 messages and 2,000 token handoffs. A wall-clock run lacked
  the live IRQ-window witness. StrictDoc 0.33.1 exported both live documents.
* NexRT.Mutate in an isolated source copy killed 4/4 service, 5/5 ELF and
  9/9 storage mutants with no build errors. No target, assembly, RTL or C#
  coverage claim. LLVM warned of incompatible functions across configurations.
  Reports below use independent profiles per executable.

.. code-block:: bash

   test -d "$out/host" || exit 1
   LLVM_PROFILE_FILE="$out/trap.profraw" "$out/host/trap_review_test"
   llvm-profdata-19 merge -sparse "$out/trap.profraw" -o "$out/trap.prof"
   llvm-cov-19 report "$out/host/trap_review_test" -instr-profile="$out/trap.prof"

.. list-table:: LLVM 19 coverage by fixture
   :header-rows: 1

   * - Test
     - Source
     - Lines
     - Branches
   * - trap_review
     - kernel.cpp
     - 72.39%
     - 50.00%
   * - smp_selection
     - scheduler.hpp
     - 51.67%
     - 77.27%
   * - tier1_flight
     - rtos_clock.hpp
     - 100%
     - 87.50%
   * - tier1_flight
     - rtos_pool.hpp
     - 100%
     - 89.58%
   * - tier1_flight
     - rtos_workqueue.hpp
     - 100%
     - 81.67%
   * - tier1_flight
     - rtos_rm.hpp
     - 78.69%
     - 75.00%
   * - rtos_gaps
     - rtos_stream.hpp
     - 98.62%
     - 61.21%
   * - rtos_gaps
     - rtos_timers.hpp
     - 96.88%
     - 70.45%
   * - rtos_gaps
     - rtos_watchdog.hpp
     - 98.82%
     - 76.19%
   * - elf_loader_amp
     - elf_loader.cpp
     - 93.20%
     - 71.33%
   * - safe_concurrency
     - mutex.cpp
     - 57.28%
     - 40.54%
   * - tier2_monitor
     - rtos_topic.hpp
     - 100%
     - 83.33%
   * - storage
     - rtos_storage.hpp
     - 77.85%
     - 66.16%
   * - cpp26_features
     - rtos_cpp26.hpp
     - 44.63%
     - 63.64%

Additional reproduction
-----------------------

Run mutation only in a disposable source copy with its own build directory.
NexRT.Mutate changes one source at a time and restores it after each test.
From the root of the copy:

.. code-block:: bash

   test -d tools/NexRT.Mutate && test -d "$out" || exit 1
   cmake -S . -B "$out/mut" -G Ninja -DCMAKE_CXX_COMPILER=clang++-19 -DRTOS_NATIVE_TOOLS=OFF
   test -d "$out/mut" || exit 1
   cmake --build "$out/mut" -j5 --target mutate_tool safe_concurrency_test tier1_flight_test \
     rtos_gaps_test elf_loader_amp_test storage_test storage_fuzz_test
   for suite in services elf storage; do
     dotnet "$out/mut/managed-tools/NexRT.Mutate/NexRT.Mutate.dll" run "$PWD" "$out/mut" --suite "$suite" || exit 1
   done

The MPS2 build used the Cortex-M3 soft-float libgcc from GNU Arm 13.2.1.
Set ARM_LIBGCC to the absolute path of its thumb/v7-m/nofp/libgcc.a.

.. code-block:: bash

   test -d "$out" && test -d ports/arm-mps2 && test -f "$ARM_LIBGCC" || exit 1
   clang++-19 --target=arm-none-eabi -mcpu=cortex-m3 -mthumb -mfloat-abi=soft \
     --ld-path="$(command -v ld.lld-19)" -Wl,--gc-sections,-T,ports/arm-mps2/link.ld \
     -O2 -ffreestanding -nostdlib -fno-exceptions -fno-rtti -Wall -Wextra -Werror -std=c++26 \
     -DRTOS_SYNC=1 -DRTOS_ARM_STRESS_WITNESS=1 -DRTOS_ARM_TIMER_INITIAL=4294967295 \
     -DRTOS_STACK_WATERMARK=1 -DRTOS_STRESS_ROUNDS=1000 -Iinclude -Isrc -Iports/arm-mps2 \
     ports/arm-mps2/{start,context,canaries}.S src/{kernel,sync,mutex,memory}.cpp \
     examples/arm_stress.cpp "$ARM_LIBGCC" -o "$out/stress.elf" || exit 1
   for n in 3 4 5; do
     timeout 20 qemu-system-arm -M mps2-an385 -display none -monitor none -serial none \
       -semihosting -icount shift=$n,align=off,sleep=off -kernel "$out/stress.elf" || exit 1
   done
