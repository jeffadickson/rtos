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
Fresh builds use ``RTOS_SMP_PARK=AUTO`` for interrupt-assisted SMP handoff.
AMP always excludes the gate. Explicit ON requires an SMP image. Use
``-DRTOS_SMP_PARK:STRING=AUTO`` to migrate an old BOOL cache or
``-DRTOS_SMP_PARK=OFF`` to reproduce spin-only behavior.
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
  privileged by default (see :doc:`portable` for user tasks), integer-only, coherent RAM, no TLS. QEMU loads initialized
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
Empty mailboxes are checked once per tick. The privileged example uses AmpLink
for cooperative warm boots. Hardware isolation of AMP images, independent
physical resets and bounded cold startup remain open under NXR-110.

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

Priority starvation and time slicing
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

On one CPU, a continuously ready task at priority 4 can starve a
ready task at priority 3. Yielding reconsiders the highest ready
priority. It does not grant the lower priority a turn. Block on an
event or sleep between work periods when lower priorities need time.
Equal-priority tasks rotate on ticks by default. Setting
``RTOS_ROUND_ROBIN=OFF`` leaves explicit yield available.

Run the following from the source root with a writable ``out`` directory.
The dual target previously ignored this CMake option. Reconfigure both
trees after updating, particularly if an old cache specified OFF.

.. code-block:: bash

   test -d "$out" && test -d examples || exit 1
   for rr in ON OFF; do
     b="$out/priority-$rr"
     cmake -S . -B "$b" -G Ninja -DRTOS_TARGET_ID=qemu-virt-dual \
       -DRTOS_CPU_COUNT=2 -Dapp="$PWD/examples/priority_stress.cpp" \
       -DRTOS_ROUND_ROBIN="$rr" || exit 1
     test -d "$b" || exit 1
     cmake --build "$b" -j4 || exit 1
     ctest --test-dir "$b" -j1 -V || exit 1
     ctest --test-dir "$b" -j1 -V --repeat until-fail:10 || exit 1
   done

For NXR-SIM-PRIO-001, a priority-5 observer on each CPU sleeps for
100 logical ticks per phase. The two workers are pinned in SMP and
local to their own image in AMP. Each increments a separate counter.
The UART mask uses bit 0 for A and bit 1 for B. Each bit indicates
actual progress since the initial snapshot. Dispatch totals include
reselection of the same task. A delayed observer can sample after the
requested wake time.

On 2026-12-13 UTC the two configurations passed 88/88 boots on QEMU
8.2.2 with Clang 19.1.1 (ARM and RV32, AMP and SMP). Each column
below covers 88 CPU observations per phase. Entries count windows
where both workers made progress.

===========================================  ========  ========
Workload                                     ON        OFF
===========================================  ========  ========
A and B busy at priority 4                   88/88     0/88
A busy at 4, B ready at 3                    0/88      0/88
A yields at 4, B ready at 3                  0/88      0/88
A and B yield at priority 4                  88/88     88/88
A sleeps five ticks at 4, B ready at 3       88/88     88/88
===========================================  ========  ========

In both unequal-priority phases with A continuously ready, B had
zero dispatches in every observation. Both SMP targets rejected
separate mutations suppressing timer rotation with slicing on and
explicit yield rotation with slicing off. The host scheduler test
checked three rotations for 4096 seeded populations (MT19937 seed
0x51ced), including sleeping competitors and priority zero. Its
Clang profile covered 90/109 lines and 83/90 branches in scheduler.hpp.
Guest counters measure progress only. Guest line and branch coverage
and physical timing were not measured. These finite windows provide
no worst-case latency bound.

Idle CPUs and pinned waiters
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

For NXR-SIM-IDLE-001 repeat the priority test commands above with
``b="$out/idle-$rr"``, ``-Dapp="$PWD/examples/smp_idle.cpp"`` and
``-DRTOS_MULTIPROCESSING=smp``. Add ``-DRTOS_STARVATION_TICKS=32`` to
exercise the optional watchdog. Run one guest at a time.

After a notification from CPU 1, all five application threads wait.
Both CPUs must record fresh idle entries during a 50-tick sleep.
In each direction a busy priority-6 sender wakes a priority-1 waiter
pinned to the same CPU. After at least 100 ticks the waiter must still
be ready with unchanged dispatch count. The sender then wakes a
priority-3 worker eligible on either CPU 32 times. Each wake follows
a fresh peer idle event and must produce work on the peer. Blocking
the sender must allow the pinned waiter to acknowledge. The probe
counts these waits independently of deadline and watchdog events.

For NXR-SIM-IDLE-002 the worker starts on CPU 1, waits for CPU 0 to
idle, then wakes the CPU-1-only waiter. Both threads must be dispatched
concurrently before either may block. The worker repeats this 64 times,
alternating directions. Idle entries count visits to the idle path.

The software SMP scheduler considers this handoff after saving the
local context under the scheduler gate. If the winner is the only
undispatched choice for an idle peer and a local alternative exists,
the local CPU reserves the best pinned alternative by effective priority.
The normal IPI path wakes the peer to pick the worker. A preemption lock
defers the handoff. A peer already running application work keeps the
normal priority policy. No CPU takes an unsaved frame from another CPU.
The extra scan is bounded by the registered thread count. Peer interrupt
latency and competing wakes can delay a handoff. This policy does not
guarantee global optimal placement or a maximum ready wait.

Ready wait watchdog
^^^^^^^^^^^^^^^^^^^

For NXR-SIM-IDLE-003, set ``RTOS_STARVATION_TICKS`` to a decimal value
from 1 to 2147483647. Zero (default) removes the scan and tracking fields.
Use ``RTOS_TRACE=ON`` (automatic on dual virt) and install an event hook
on each CPU. The first scheduling observation of a ready, unselected
thread starts the timer. The first observation still waiting at or past
the threshold emits ``trace::ev_starvation`` (0x000D) once. The argument
is the registry slot and the source is the observing CPU. Use the same
configuration for every translation unit that shares thread storage.

The watchdog uses unsigned logical tick differences and ignores running
threads on both CPUs. Dispatch or withdrawal resets the interval.
Each dispatch decision adds one bounded registry scan. The event hook
runs inside the scheduler critical section and must be short, nonblocking
and free of scheduler calls. Alerts are diagnostic only. A long legitimate
priority exclusion can trigger one. A stopped scheduler cannot report.
The probe checks alert deltas after each pinned task has blocked so
earlier startup waits are independent.

Verification of the handoff and watchdog
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

On base 416a2ec with these changes, Clang 19.1.1 and QEMU 8.2.2 in WSL,
run the repeat command above with 25 repetitions per architecture and
round-robin setting at threshold 32. All 100 boots reported 64 migrations,
64 direct peer wakes and two alerts for the two measured waits. With
threshold zero and round-robin enabled, five repeats per architecture
passed with identical work counts and zero alerts. Early runs on both
targets counted earlier startup alerts against the first wait. The final
probe takes a separate baseline for each interval. No hardware timing
or guest line and branch coverage was measured.

Host CTest case ``idle_balance`` enumerates 16384 randomized placements
(MT19937 seed 0xa11d1e) and checks rollover, duplicate observations,
withdrawal and rearming. LLVM coverage for this test alone reached
15/15 lines and 20/20 branches in ``balance_idle``, 18/18 lines and
14/14 branches in ``observe_waits``. Four separate mutations were caught
(disable handoff, ignore preemption lock, late threshold, repeat alert).
Dual CMake rejected -1, 010, 2147483648 and abc. No byte fuzzing ran.

Historical baseline
^^^^^^^^^^^^^^^^^^^

On base c811b8a with this probe, Clang 19.1.1 and QEMU 8.2.2 in WSL,
the repeat command passed 40/40 boots (10 per architecture and setting).
All 2560 direct wakes ran on the intended peer. In all 40 final phases
CPU 0 entered idle, the worker ended on CPU 1 and the pinned waiter saw
zero dispatches during the window. Neither deadline nor watchdog events
were recorded. Local selection skips running threads. Moving the worker
to make room would require a separate migration decision.

Before the startup handshake one ARM OFF boot exceeded the 1000-tick
setup limit with zero secondary idle entries. Its cause remains open.
In separate pre-handshake ON builds both guests rejected each injected
fault (suppress idle events, exclude the mobile task from CPU 1, raise
the pinned priority to 7). Host scheduler_test exercised 4096 randomized
cases (MT19937 seed 0x51ced). LLVM coverage of src/scheduler.hpp in
that test reached 90/109 lines and 83/90 branches. Guest coverage was
unmeasured. The probe takes no external input and had no byte fuzzing.

Simulation limits
~~~~~~~~~~~~~~~~~

Simulation excludes flight, hardware scheduling and tickless idle.
The optional protected configuration is documented in :doc:`portable`. General peripheral routing on virt, noncoherent caches, CPU hotplug,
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
  trap option. See :doc:`protection` for single-CPU PMP and user mode.
* Boot-reserved pool handles support restart on the software scheduler.
  Indexed notifications, stream trigger levels and explicit startup tables
  are optional. See :doc:`services` for PollSet, slab queues, preemption
  locks, and the limits of the RV32 interrupt adapters.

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

Remote wakeups, mailbox consistency and fault records
-----------------------------------------------------

* NXR-SIM-SMP-002. A peer holding a PreemptLock cannot dispatch a new
  waiter. Under the scheduler gate, suppress the reschedule IPI until
  the outer unlock's unconditional scheduling decision. The waiter stays
  ready. This does not suppress timers or change IRQ masking. The SMP
  example pins a listener behind two nested locks, notifies from CPU 0,
  yields 32 times, checks for redundant IPIs and verifies delivery on
  outer unlock. A second notification exercises the unlocked path.
* NXR-SIM-AMP-002. A modular distance outside [0, capacity] invalidates
  the queue snapshot. ``occupancy(count)`` returns false without changing
  count. Neither endpoint can make progress, so both ``is_empty()`` and
  ``is_full()`` are true. Only reset with both endpoints quiescent. Valid
  distances cannot detect all resets, overwritten payloads or ABA reuse.
* NXR-SIM-FAULT-001. Rebuild all consumers of Thread and ThreadInfo when
  user mode is enabled. Read ``fault_address`` only if ``fault_address_valid``
  is true. RV32 treats zero mtval as unavailable, even at address zero.
  ARM reads the fault register before clearing status or switching tasks.
  Addresses are diagnostics for the trusted observer. Quarantined user
  tasks stay stopped. No application restart is inferred from quarantine.

Reproduction and evidence
~~~~~~~~~~~~~~~~~~~~~~~~~

Based on b143598 with the changes described here. Ubuntu WSL, Clang/LLVM
19.1.1 and QEMU 8.2.2. Use the existing host and dual commands above,
the guards and dualpool commands in :doc:`protection` and two separate
protected dual builds from :doc:`portable` with C++20 and C++26.
Run each of the five QEMU build directories as follows.

.. code-block:: bash

   test -d "$build" || exit 1
   cmake --build "$build" -j4
   ctest --test-dir "$build" -j4 --repeat until-fail:25 --output-on-failure

All 54 host tests passed. Each of the four dual profiles passed 100
executions and the guards profile passed 50. Static ELF audits passed on
26 images. Dual protection checks two survivors, four denied store
addresses and two undefined instructions without a valid address. Single
CPU tests also verify denied reads. No physical board or target coverage.

The original code failed both SMP examples and accepted a stale slot
with head minus tail equal to nine in an eight-slot ring. The host
mailbox test now checks 4096 malformed distances (mt19937 seed 0xA4C012)
and a full ring starting at UINT32_MAX minus three. Four mutations in
disposable builds were caught. Removing the receive bound or rejecting
exact capacity failed elf_loader_amp. Ignoring peer preempt_depth failed
both SMP images. Forcing fault address validity false failed both
protected AMP images. LLVM host line / branch coverage for rtos_amp.hpp
in elf_loader_amp was 61/61 and 14/14. scheduler.hpp in smp_selection
was 62/124 and 51/66. That fixture does not execute target IPIs.

LF SHA-256 of the tested source files

.. code-block:: text

   05cd1982a2938bed5dac041d3311a5f67d0323fc2d3ce8bfd05039b62d744474  include/rtos_amp.hpp
   8e638e8935b160421a510e8ef642161f94dbeb083416aa4177bc2a1ef7995394  src/kernel.cpp
   5eafbccab17f8c0804138366aa1a43f99eea9bb65d8ecb10b0bc9fb704dfc2f5  examples/isolated_dual.cpp

Cooperative AMP restart (NXR-SIM-AMP-003, draft)
------------------------------------------------

Use the opt-in ``rtos::amp::AmpLink<T, Capacity>`` in
``rtos_amp_link.hpp`` when a live peer can outlast a software image.
It reuses the two AmpChannel rings, adding sender and receiver generations
because valid queue lengths alone cannot identify stale data. This changes
the wire layout. Rebuild both images together with identical pointer-free
payload layouts. The example with eight 32-bit payloads per direction
and one test marker reserves 416 bytes of the 4096-byte page.

* Clear the link only on coordinated cold boot. Keep the page coherent
  and intact across local boots. Stop the previous local executor first.
  Serialize all operations per endpoint and keep Session in private RAM.
* Call begin once per boot with endpoint 0 or 1. Retry connect on waiting
  or changed with a deadline. Count discards on each call. Only the
  consumer advances its tail. The first current packet stays queued.
* Retry full or empty with a deadline. A peer can acknowledge a new
  generation before it drains the old ring. In the ThreadPool stress run
  this ordering initially failed on both architectures. The example now
  sleeps one tick per retry with a 500-tick budget per phase or exchange.
  The host regression forces the early sender to see full before retry.
* On changed, reconnect and reconcile outstanding application work.
  Publication does not guarantee delivery. Use application acknowledgements
  where needed. Stop on corrupt or exhausted and coordinate recovery.
  UINT32_MAX is terminal until both endpoints cold boot.

The privileged stock AMP example fills both rings, restarts CPU 1, fills
both again, then restarts CPU 0. The assembly entry masks interrupts,
rebuilds private zero-initialized state and re-enters multicore_main.
The survivor retains its kernel and session, detects the generation change
and reconnects. After both restarts the pair checks 32 fresh exchanges.
In a disposable copy, appending ``volatile unsigned initialized_probe=1;``
to examples/multicore.cpp caused all four AMP links to fail the .data
assertion as required. The RV release flag is separate from .data.

This assumes trusted cooperative callers and a running local tick.
The deadline does not cover a stopped clock. No watchdog, peripheral or
DMA recovery, power loss, noncoherent RAM, protected image restart,
SMP core restart or physical board reset was exercised.

Verification on base a527c05
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

WSL Ubuntu 24.04, Clang 19.1.1 and QEMU 8.2.2. Repeat the dual commands
above with three separate build directories, using default settings,
``-DRTOS_THREAD_POOL=ON -DRTOS_NOTIFY_SLOTS=4`` and
``-DRTOS_USER_MODE=ON -DRTOS_CXX_STANDARD=20`` respectively.
All used C++20. Each passed 100 repetitions of four cases, 1200/1200
total. Only the 400 privileged AMP runs exercised warm boots. All 18
ELFs passed the static audit above. Firmware line and branch coverage
were unmeasured.

The host commands above passed 55/55. The restart fixture passed another
100 repetitions. Each runs 10000 randomized reset rounds (MT19937 seed
0x52455354), two concurrent endpoints with 20000 iterations each, and
negative cases including a corrupted head. Four independent temporary
mutations were caught by assertions. In connect remove each generation
comparison in turn, in begin change the exhaustion test to strict greater
than, and in send declare full one slot early. ASan and UBSan passed.
LLVM coverage for rtos_amp_link.hpp in the fixture was 74/74 lines and
57/58 branches. Thread interleavings vary between runs.

.. code-block:: bash

   test -d "$out/host" && test -d tests || exit 1
   LLVM_PROFILE_FILE="$out/%m.profraw" ctest --test-dir "$out/host" -R '^amp_restart$' --repeat until-fail:100
   LLVM_PROFILE_FILE="$out/amp.profraw" "$out/host/amp_restart_test"
   llvm-profdata-19 merge -sparse "$out/amp.profraw" -o "$out/amp.prof"
   llvm-cov-19 report "$out/host/amp_restart_test" -instr-profile="$out/amp.prof"
   clang++-19 -std=c++20 -Wall -Wextra -Werror -Iinclude -pthread -O1 -fsanitize=address,undefined tests/amp_restart.cpp -o "$out/linkasan"
   "$out/linkasan"

LF SHA-256

.. code-block:: text

   04a59d9b6701f8812fe5b5d6c4f958adaefbb1402fb17bf1936d2ea4619b6aa8  include/rtos_amp_link.hpp
   75cb1adce331260e446d2cbb2e6c5764a308d5afcf3794b2029e01ad26dc7745  tests/amp_restart.cpp
   0d71c5d1a0f12a4ec620fbbee3674a8ffb634eaea84c3fa19715a9d1bd7d22b5  examples/multicore.cpp

Extended software stress on bfc6b1f
-----------------------------------

On 2026-12-12, WSL Ubuntu 24.04, Clang 19.1.1, CTest 3.28.3,
QEMU 8.2.2. Use the three dual configurations above, replacing
``until-fail:100`` with ``until-fail:300``. Each of arm-amp, rv-amp,
arm-smp and rv-smp passed 300 times per configuration (3600/3600).
The 1200 privileged AMP cases exercised 2400 independent warm restarts
(NXR-SIM-AMP-003). Protected cases exercised their separate isolation
workload. No physical hardware or experimental scheduler was used.

For sustained contention, in a disposable copy of examples/multicore.cpp
increase SMP iterations per worker from 300 to 30000 and expected passes
from 900 to 90000. Increase the AMP exchange count and final tick threshold
from 32 to 4096. Leave deadlines unchanged. SHA-256 of the modified example
was 4d0402ab71bd36abffad631d781bb3ad1b579f83baf3938cf78ecd795b2a7f5e.
Rebuild the ThreadPool profile and use ``--repeat until-fail:3`` with
four parallel cases. All 12 passed, including 540000 SMP critical sections
and 24576 AMP exchanges. Slowest case was rv-amp at 9.64 seconds against
a ten-second CTest limit. Host load can affect this margin. Wall time
does not measure interrupt latency.

Run the MPS2 timer-wrap commands above with C++20, 25000 rounds and a
120-second timeout. All three shifts passed with 50000 messages and
50000 token handoffs each. The host commands below use the instrumented
host build above and a fresh output directory.

.. code-block:: bash

   test -d "$out/host" || exit 1
   export LLVM_PROFILE_FILE="$out/%m.profraw"
   seq 1 1024 | xargs -n1 -P2 "$out/host/ipc_random_test"
   ctest --test-dir "$out/host" -j2 --repeat until-fail:500 --output-on-failure \
     -R '^(amp_restart|ipc_wait_order|smp_selection|synchronization|mutex_inheritance|synchronization_edges|synchronization_deadlines|lifecycle|services|scheduler)$'

All 3072 seed/capacity combinations passed (153600000 IPC operations).
Seed zero returned the expected error code 2. All 5000 host repetitions
passed. Each amp_restart run reuses the same randomized sequence, while
the concurrent part depends on host scheduling. Use separate LLVM 19
profiles per binary because combining different fixture configurations
produced mismatched function warnings. In the isolated campaign profiles
rtos_amp_link.hpp reached 74/74 lines and 58/58 branches in amp_restart,
sync.cpp 82/166 and 34/116 in ipc_random, and scheduler.hpp 62/124 and
51/66 in smp_selection. Firmware coverage was unmeasured. No new mutation
campaign ran during this stress-only pass.

Interrupt-assisted handoff experiment
----------------------------------------

NXR-SIM-SMP-003 is a draft for the two coherent QEMU virt CPUs only.
The 69-minute service test had 39 deadline misses in 6696 SMP boots,
including 24 RV32 and 15 AArch64. All 6696 AMP boots passed. See
:doc:`services` for the original logs, workload and clock controls.
A waiting vCPU can consume its execution window while the CPU holding
the gate is descheduled. There is no evidence here that changing file
or packet handling would resolve this scheduling problem.

In the historical comparisons below, default means the FIFO spin gate
and assisted means the original interrupt-assisted gate. Keep the 7000
guest ticks and ten-second CTest timeout. A passing functional replay
does not establish a worst-case bound. Never use this protocol with
more than two participants, unmasked local IRQs, CPU removal, a shared
external interrupt source or an independent reset of the lock owner.

**Protocol.** The existing depth counter keeps nested entries local.
The outer entry reserves a ticket with an acquire-release operation
to order successive reservations even across wrap. The serving word
has a 31-bit ticket and one parked bit. Each CPU publishes its own
readiness bit after local interrupt setup. Until both bits are set,
contenders poll on the original ticket. After 32 short probes with
both wake paths ready, the
only possible waiter marks the serving word with a strong compare
and exchange. If release wins, the failed operation acquires the
published ticket. Otherwise the owner checks under the gate whether a
new interrupt is needed, publishes the next ticket and then signals
if needed. The sender cannot touch protected state after publication.
A parked CPU waits for both ownership and a pending level. This keeps
a delayed write from arriving after the receiver has cleared the source.
The peer might already have requeued, so both ownership comparisons
ignore the parked bit. Only the ticket grants access.

RV32 temporarily enables only MSIE in mie during the wait. Global
interrupts stay masked. A gate-protected flag preserves a real MSIP
reschedule until the trap acknowledges it. That level also satisfies
the wait, so the sender skips a duplicate write. AArch64 reserves GICv2
SGI 2 above SGI 1 and timer PPI 30. It temporarily lowers the priority
mask, clears only the SGI 2 source byte and restores the mask. This
allows a wait inside an active timer handler. IRQ masking and normal
reschedule delivery resume under the existing port rules. Hardware
ordering and peripheral behavior outside these models are unverified.

**Replay.** Start in the NexRT root with the Clang 19.1.1 and QEMU
8.2.2 environment above. The contention cases run a serialized TCG
engine with icount shifts 3, 4 and 5. Keep this test option off for
ordinary builds. Without the experimental gate the three known
deadline failures are expected to fail CTest visibly.

.. code-block:: bash

   test -d ports/multicore && test -d examples || exit 1
   out=$(mktemp -d) || exit 1
   test -d "$out" || exit 1
   for gate in OFF ON; do
     for user in OFF ON; do
       b="$out/$gate-$user"
       cmake -S . -B "$b" -G Ninja -DRTOS_TARGET_ID=qemu-virt-dual \
         -DRTOS_CPU_COUNT=2 -DRTOS_IO_STRESS=ON -DRTOS_USER_MODE="$user" \
         -DRTOS_THREAD_POOL=ON -DRTOS_NOTIFY_SLOTS=4 \
         -DRTOS_SMP_PARK="$gate" -DRTOS_SMP_CONTENTION_TESTS=ON || exit 1
       test -d "$b" || exit 1
       cmake --build "$b" -j2 || exit 1
       ctest --test-dir "$b" -j2 -V
       ctest --test-dir "$b" -R icount -j1 -V --repeat until-fail:5
     done
   done

**Initial evidence at 6ed14c2, 2026-12-12.** Baseline 299e210. The first implementation
could hang if a peer requeued immediately. QEMU showed next ticket
0x2a and serving 0x80000028 with CPU 0 waiting for 0x28. Ignoring the
waiter bit in the ownership tests fixed that prototype race.
The host regression forces this sequence over the wrap boundary.
The 57 host tests passed. The new test includes 100000 critical
sections with MT19937 seeds 0x53a000 and 0x53a001. Host scheduling
remains nondeterministic. Changes removing the waiter mask, interrupt
assertion, cleanup or registration each triggered an assertion.

.. code-block:: bash

   test -d "$out" && test -d src && test -d tests || exit 1
   clang++-19 -std=c++20 -O2 -pthread -Wall -Wextra -Werror -Isrc \
     -fprofile-instr-generate -fcoverage-mapping tests/dual_gate.cpp -o "$out/unit"
   LLVM_PROFILE_FILE="$out/unit.raw" timeout 20 "$out/unit"
   llvm-profdata-19 merge -sparse "$out/unit.raw" -o "$out/unit.prof"
   llvm-cov-19 report "$out/unit" -instr-profile="$out/unit.prof"

LLVM coverage of src/dual_gate.hpp was 22/22 lines and 10/10 branches.
Interrupt controller operations and target kernel paths have no target
line or branch measurement. All 24 service image ELF audits passed.
The eight AMP flat binaries were unchanged across the two gate settings.
The four default SMP binaries matched the 69-minute campaign byte for byte.

The normal plus serialized screening sweep passed 17/20 by default
and 20/20 with interrupt assistance. Both RV32 shift-5 tests and
protected ARM shift 4 missed the deadline on the default path.
Using the translation-block trace procedure in :doc:`services`,
privileged RV32 shift 5 went from 72963150 block entries before
failure to 2506014 before success. Shift 4 passed in both cases
with 49945533 and 2271474 entries respectively. These are different
execution paths and block sizes. No speedup factor follows from them.

The serialized repeat run passed 60/60 with the new gate. The default
passed 45/48 attempted cases because CTest stopped repeating each of
the three failing configurations on its first miss. Three malformed
configurations were rejected (AMP-only parking, contention without I/O
and AMP-only contention). The separate stock multicore and isolation
examples passed 8/8 with parking enabled and contention tests disabled.

For a wall-clock comparison, alternate gate order each round for
20 rounds. For each gate setting run the OFF and ON user builds
concurrently with ``ctest --test-dir "$b" -E icount -j2 --output-on-failure``.
Each gate passed 160/160 boots. Mean CTest elapsed seconds per boot
across 40 samples per row were as follows, with other jobs on the host.

==============  ===========  ===========
Target          Spin         Assisted
==============  ===========  ===========
AArch64 SMP     0.938        2.026
RV32 SMP        1.300        3.265
AArch64 AMP     1.793        1.725
RV32 AMP        2.221        2.398
==============  ===========  ===========

The assisted path was slower for both SMP workloads. Identical AMP
images also show variation.
This shorter sample cannot establish a change in rare failure rates.

**Initial limitations.** With both virtual CPUs pinned to one host CPU
and no icount, all four single-thread TCG runs passed with the new
gate. All four multi-thread TCG runs still missed the deadline
(ticks 7009 through 7370). The previous default failed all eight.
The host workload differed between those controls. The new gate
does not guarantee progress within seven seconds on an overcommitted
host. Keep SMP timing open. This experiment does not repeat the
original 69-minute duration.

Handoff and startup corrections, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

With the images from 6ed14c2 and both QEMU threads restricted to CPU 0,
all eight multi-threaded SMP controls missed the guest deadline (two
architectures, two user settings and two gate settings). Changing the
timer retry interval alone still missed all four assisted cases and
was discarded. A temporary RV32 privileged build counted 13152484
returns from WFI across 1209 registrations before failure. The old
owner could be descheduled on interrupt injection while the receiver
kept returning from WFI on the pending interrupt without a grant.
A host test pauses the sender at injection until the receiver finishes.
The old order timed out. Granting first removes this dependency.
Real pending scheduler interrupts can still wake WFI repeatedly.

A separate stock ARM SMP timeout occurred during secondary startup.
Repeated QEMU monitor samples showed serving 0x800004e6 and next
0x4e8. CPU 1 had the grant but was asleep in register_hooks with a
saved GIC priority mask of zero. CPU 0 waited behind it in the timer
trap. The new readiness check prevents either CPU from parking then.
Both defects were in the experimental path. These observations cannot
explain every miss on the original spin path.

**Regression scope.** Use the build recipe above with parking enabled.
For this run the icount repeats used -j2. The combined screen passed
20/20 and the additional serialized TCG runs passed 60/60. The static
symbol audit passed on all 12 ELFs. With both I/O and contention options
off, the stock examples passed 8/8. For each user setting run
``ctest --test-dir "$b" -R smp -j2 --repeat until-fail:20 -V``
(80/80 boots combined). The privileged build also passed 50/50 with
``-R '^arm-smp$' -j1 -V --repeat until-fail:50``.

For the constrained service replay, run this pair ten times for each
user setting, using the I/O build directory as b. Run sequentially.

.. code-block:: bash

   p="$b/ports/multicore"
   test -d "$p" || exit 1
   common=(-accel tcg,thread=multi -smp 2 -nic none -display none -monitor none -serial stdio)
   timeout 10 taskset -c 0 qemu-system-riscv32 -M virt -bios none \
     -kernel "$p/rv-smp.elf" "${common[@]}" || exit 1
   timeout 10 taskset -c 0 qemu-system-aarch64 -M virt,gic-version=2 \
     -cpu cortex-a53 -semihosting -kernel "$p/arm-smp.bin" "${common[@]}" || exit 1

All 40 produced NexRT PASS with exit zero. Maximum elapsed seconds
for privileged and protected images were 1.406 and 0.944 on AArch64,
2.653 and 3.534 on RV32. The workload, guest deadline and external
timeout were unchanged. A separate instrumented ARM run on two host
CPUs hit the external timeout during development. Its cause remains
unknown. Instrumentation changes scheduling.

**Host verification.** In a clean scratch copy with src and tests:

.. code-block:: bash

   test -d src && test -d tests || exit 1
   clang++-19 -std=c++20 -O2 -pthread -Wall -Wextra -Werror -Isrc \
     -fprofile-instr-generate -fcoverage-mapping tests/dual_gate.cpp -o unit
   LLVM_PROFILE_FILE=unit.raw timeout 20 ./unit
   llvm-profdata-19 merge -sparse unit.raw -o unit.prof
   llvm-cov-19 report ./unit -instr-profile=unit.prof

Clang coverage of src/dual_gate.hpp reached 31/31 lines and 18/18
branches. Guest MMIO and kernel coverage were unmeasured. The test
uses the two seeds above, 2000 early entries, duplicate CPU readiness,
immediate requeue at wrap, paused injection, delayed delivery and
coalescing with a real reschedule. Six isolated mutations triggered
assertions (remove ticket masking, always signal, skip pending check,
skip cleanup, omit registration, invert startup readiness). Sending
before publication instead hit the six-second timeout. There is no
byte input parser in this gate and no new byte fuzzing was performed.

The host suite passed 57/57 with ``ctest --test-dir "$host" -j2
--output-on-failure`` against the existing host build. The tested
SHA-256 prefixes are 24b982f21933 (dual_gate.hpp), 8f289a5c9d11
(kernel.cpp), 1b54d57fcebb (multicore rtos_port.hpp) and 2b9843cdfa44
(dual_gate.cpp). The twelve default service binaries matched the
earlier controls byte for byte. All eight AMP binaries also matched
across gate settings.

**Concurrent comparison.** Repeating the 20-round alternating procedure
above gave 159/160 default passes and 160/160 assisted passes. In
round 12 protected RV32 SMP with the default gate reached tick 7000
at io_stress.cpp line 292 on CPU 1. File and network sweeps were
406 and 451, with client counts 115 and 143. These counters establish
prior progress but cannot identify where time was lost.
Mean CTest seconds for successful boots only follow. There were 40
samples per cell except 39 in the default RV32 SMP cell.

==============  ===========  ===========
Target          Spin         Assisted
==============  ===========  ===========
AArch64 SMP     1.218        1.660
RV32 SMP        1.994        2.568
AArch64 AMP     1.824        1.657
RV32 AMP        2.478        2.458
==============  ===========  ===========

Other jobs ran concurrently. Keep NXR-SIM-SMP-003 in draft.
Ordinary SMP completions were slower on average.
This sample cannot establish the rare failure rate
or hardware timing.

QEMU SMP handoff and reschedule verification, 2026-12-12
--------------------------------------------------------

For NXR-SIM-SMP-003 and NXR-SERVICE-009, AUTO now parks a waiting
CPU once both local interrupt interfaces are ready. A spinning waiter
can consume host time needed by the owner. The 7000-tick guest deadline
and ten-second host timeout are unchanged. OFF retains spin-only behavior.

The ready set holds the actual work. While holding the gate, the sender
signals only the first outstanding request per destination. The handler
clears the latch under that gate before selection. Later changes can
signal again even before interrupt return. ARM SGI 2 still wakes a waiter
independently of SGI 1. RV32 retains an asserted scheduler MSIP when
finishing a gate wait. Neither port counts notifications as jobs.

Tested on base a50d50e with this change, Clang 19.1.1 and QEMU 8.2.2
under WSL. Use the I/O configuration above with AUTO and OFF in separate
trees for both user modes. For each gate launch the four SMP cases
concurrently with the ordinary CTest arguments and
``-accel tcg,thread=multi``, first under ``taskset -c 4-7``, then
unpinned. Alternate gate order for six rounds starting with AUTO.
Median wall times below use nearest rank among successful boots.

============  ==============  ==============  ==============
Gate          CPUs 4 to 7     Unpinned        Unpinned median
============  ==============  ==============  ==============
AUTO          24/24           24/24           1.97 s
OFF           0/24            24/24           0.73 s
============  ==============  ==============  ==============

All 24 restricted OFF cases reported guest deadlines. AUTO also passed
40/40 serial boots pinned to host CPU 0 (ten per SMP case), 20/20 I/O
CTest cases and 60/60 additional serialized replays at shifts 3 to 5.
Stock examples passed 88/88. Static ELF audits passed 28/28. Four old
OFF and eight AMP binary images matched byte for byte. Four invalid
configurations were rejected, including explicit ON with AMP alone.

In separate instrumented ARM replays, sample SGI 1 pending sources after
handler acknowledgement under the gate. At shift 5 the previous assisted
build saw 2 repeats with user mode and 122 without. The new build saw
zero across six cases. All twelve boots passed. This isolates repeat
signalling. It does not attribute the spin-only misses to those repeats.

Host CTest passed 57/57. The gate test includes 50000 randomized latch
events (MT19937 seed 0x51a1). Clang coverage for src/dual_gate.hpp was
38/38 lines and 20/20 branches. Nine of ten deliberate mutations hit
assertions and one timed out at six seconds. Guest interrupt paths have
no coverage instrumentation. No byte fuzzing was performed. This short
comparison leaves the 69-minute recurrence rate and hardware timing open.
