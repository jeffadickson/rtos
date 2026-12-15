RISCue MT2 simulation
=====================

NXR-MT2-001 uses the regular software scheduler on a private simulation
target. Leave the obsolete ``RTOS_RISCUE_BANKED`` option off. This target
requires the companion RISCue ``experiments/mt2`` subproject. Use sibling
checkouts or set ``RISCUE_ROOT`` to the RISCue source directory.

.. code-block:: bash

   test -d ../RISCue/experiments/mt2 && test -d ports/riscue || exit 1
   cmake -S . -B build/mt2 -G Ninja -DRTOS_TARGET_ID=riscue-mt2 -DBANKS=4
   cmake --build build/mt2 -j2
   ctest --test-dir build/mt2 -j3 -V

Use Clang/LLD 19, the RV32IM ILP32 multilib of riscv64-unknown-elf-gcc,
its nm and objcopy, and Verilator 5.048. AUTO uses C++20 here. BANKS
selects 4, 8, 16 or 32 resident slots. The test reserves the last slot
for idle and limits application registration to three. Separate kernel
and fast banks do not reduce this count. All code is trusted M-mode.
No SMP, SMP migration, PMP, dynamic thread reuse or hardware scheduling.

The boot code loads the synthetic frame's SP, GP, TP and entry PC into
each resident bank. After boot ``Thread::context`` is null. The port never
reads that stack frame again. On a trap the hardware saves the interrupted
PC and interrupt-enable bit and advances machine ECALL by four exactly
once. The kernel calls ``rtos_trap(nullptr,cause)`` on its own stack and
selects the next bank before returning. Only mret activates that bank.

The example acknowledges one external line either via register_external_irq
or via a dedicated stackless assembly entry. With the fast vector selected,
MEIP bypasses the C++ callback and may interrupt bank zero even while MIE
is clear. Never call kernel services or share mutable kernel data there.
Ordinary threads still mask MEIP with MIE. The source must deassert the
line upon acknowledgement. A second trap from fast code stops the core.

Verification
------------

The four-slot simulation executed two workers, sleeps, round-robin yields,
timer IRQs and 24 external requests per run. Seeds 1 through 24 plus
27, 414 and 1057 gave 648 requests per profile. Mean pin-to-ack cycles
were 992.59 for RAM frames, 442.61 for MT2 with the same callback and
33.51 with the dedicated handler. The fast path interrupted bank zero
205 times. The slowest observed fast acknowledgement took 86 cycles.
Events were timed from the preceding ACK, so arrival phases differ.
The sleep-paced workload took about 424 thousand cycles in all three cases.
See the companion README for exact RTL revision, verification commands,
coverage and scope. No physical frequency or worst-case bound is implied.

MT3 hardware selection
----------------------

NXR-MT3-001 adds a second simulation target. The default production
scheduler is unchanged. Use the same prerequisites as MT2 and the
companion RISCue experiment version 0.1.0-experimental.

.. code-block:: bash

   test -d ../RISCue/experiments/mt3 && test -d ports/riscue || exit 1
   out=$(mktemp -d) || exit 1
   test -d "$out" || exit 1
   for banks in 4 8 16 32; do
     b="$out/b$banks"
     cmake -S . -B "$b" -G Ninja -DRTOS_TARGET_ID=riscue-mt3 -DBANKS="$banks" || exit 1
     test -d "$b" || exit 1
     cmake --build "$b" -j1 && ctest --test-dir "$b" -j1 -V || exit 1
   done

NexRT still owns thread state, priority inheritance, timeouts and locks.
The port writes changed effective priorities to CSR 0x7c7, then publishes
the eligible set and rotation request to 0x7c8. It checks the pending
selection from 0x7c9 against the ready mask. The kernel never writes a
second bank selection. Only its final mret activates that decision.
The stackless fast vector must leave all scheduler state untouched.

The fixed profile can reuse the last mask on an explicit yield by a
ready thread with synchronization, tickless operation and budget
monitoring disabled. A timer, normal interrupt, sleep, exit or priority
update recomputes the set. Never modify a thread descriptor directly.
The synchronization profile restricts the mask to a ready preemption
lock owner and suppresses rotation until release.

The mt3 and full profiles measure two workers and all application slots
respectively. The oracle profile compares against Scheduler::pick and
tests nested preemption locks and priority changes. The full_checked
profile compares every choice under full occupancy, including cached
yields. All four are PLAIN RV32IM simulations without PMP, user mode,
SMP, ThreadPool, fault injection or hardware redundancy.

On the paired four-bank workload, seeds 1 through 24 with 24 external
interrupts per seed, fast-vector ECALL to mret averaged 916.80 cycles
on MT2 and 720.62 on MT3. Mean interrupt acknowledgement was 33.56 and
33.59 cycles respectively. The register bank fast path is shared. These
are simulated cycles with different interrupt phases and no clock
closure. See RISCue experiments/mt3/README.md for full conditions,
coverage and formal scope.

Verification on 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~

The 160 cases passed with the working RISCue pipeline based on 665a904
and NexRT based on 29b7243. This includes 96 CPU workloads, 52 malformed
command probes and 12 differential runs totaling 600000 randomized
decisions. The four-bank hardware selector also passed an independent
pairwise ordering proof. It excludes the firmware and integrated CPU.
Verilator reported 47/47 lines and 142/144 branch points per bank count
for mt3_scheduler.sv and 39/39 and 20/20 for the generated banks.svh.
All 16 images passed the static-only ELF audit. Target C++ line and branch
coverage was unavailable.

The first host run found a duplicate PREEMPT_DEPTH mutation anchor in
the comparison code. Giving the oracle a distinct guard restored the
unique production mutation site. All 56 host tests then passed. Only
the four oracle binaries changed. All 24 affected cases and their four
ELF audits passed again. The final 96 workloads observed 20886 hardware
decisions and 336 fast trap entries while a result was pending.

Direct kernel-bank return
-------------------------

NXR-MT3-002 uses the private kernel register bank as temporary storage.
The MT3 vector reloads the stack pointer from mscratch and tail-calls
``rtos_mt3_trap(mcause)``. Hardware has already saved the interrupted
bank and advanced a synchronous ECALL. The dispatcher finishes with
``mret`` in bank zero. No kernel caller resumes, and the next ordinary
entry starts with a fresh stack. A nested fast interrupt uses its separate
bank and returns to the interrupted kernel instruction. This depends on
the MT3 trap contract. Ordinary RAM frames and MT2 retain their own ABI.

The compiler specializes the common trap body for an explicit yield
from a ready thread with a published mask. The eligibility restrictions
above still apply. Both paths validate the returned bank, check outgoing
and incoming stack guards, account execution time and run the software
comparison when enabled. The four-bank measured image built with Clang
19.1.1 has no stack accesses in the specialized yield body. The original
entry saved nine registers on a 48-byte frame. The slow path and checked
images can still spill. Text grew from 5356 to 5568 bytes in the two-worker
image. BSS stayed at 3376 bytes.

Reproducing the comparison
~~~~~~~~~~~~~~~~~~~~~~~~~~

Use the MT3 build instructions above in separate build trees for NexRT
e5283b3 and this change. Use the same RISCue source and simulator for both
images. These trials used the local RISCue checkout based on 90a892f,
including its existing pipeline edits, Verilator 5.048, Clang/LLD 19.1.1,
RV32IM plus Zicsr, ILP32, C++20, -O3, -fvectorize and -fslp-vectorize.
There is no vector ISA. To use CTest for a 24-seed replay, configure each
tree with the following extra argument and restrict the tests as shown.

.. code-block:: bash

   # Set src, rv and out to existing NexRT, RISCue and scratch directories.
   test -d "$src" && test -d "$rv" && test -d "$out" || exit 1
   for n in 4 32; do
     b="$out/replay$n"
     cmake -S "$src" -B "$b" -G Ninja -DRTOS_TARGET_ID=riscue-mt3 \
       -DRISCUE_ROOT="$rv" -DBANKS="$n" \
       '-DMT3_SEEDS=1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;16;17;18;19;20;21;22;23;24' || exit 1
     test -d "$b" && cmake --build "$b" -j2 || exit 1
     pattern='^mt3_(fast|normal)_'
     if test "$n" = 32; then pattern='^full_normal_'; fi
     ctest --test-dir "$b" -j2 -V -R "$pattern" > "$out/timing$n.log" || exit 1
   done

For each profile and route divide the sum of ``ecall_sum`` by total
``returns`` and the sum of ``ack_sum`` by total ``irq``. ECALL includes
sleep and other synchronous scheduling requests. Each seed drives 24
level-held IRQs. The next delay starts at acknowledgement, so changing
the firmware can change interrupt phase even for identical seeds.

Four-bank measurements in simulated cycles
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

==========================  ==========  ==========
Metric                      Baseline    Direct
==========================  ==========  ==========
Fast ECALL to return            720.62      560.64
Normal ECALL to return          718.95      559.38
Fast pin to ACK                  33.59       33.43
Normal pin to ACK               424.98      354.09
Fast largest ACK                    71          62
Normal largest ACK                1867        1544
==========================  ==========  ==========

Each cell covers 3120 returns or 576 requests. Mean total cycles for
the sleep-paced fast workload changed only from about 423607 to 423371.
The ECALL reduction is specific to dispatch. Clock rate, worst-case bounds
and physical device timing remain open.

Full occupancy at 32 banks
~~~~~~~~~~~~~~~~~~~~~~~~~~

With 31 workers and normal IRQ routing, the initial seeds 27, 414 and
1057 gave a larger observed ACK maximum after the change (4076 to 4617).
An independent replay with seeds 1 through 24 gave the opposite ordering
(4886 at seed 16 to 4700 at seed 14). Keep both observations when
assessing the sensitivity of interrupt latency to scheduling phase.

Across the latter replay each image completed 9384 synchronous returns
and 576 IRQ acknowledgements. Mean return cost fell from 1033.09 to
879.84 cycles and mean pin-to-ACK cost from 776.62 to 678.40 cycles.
Mean total simulated cycles fell from 1050686.625 to 957659.125.
These results cover the full profile without the software oracle.

Regression and coverage
~~~~~~~~~~~~~~~~~~~~~~~

The default 4, 8, 16 and 32 bank suites passed 160/160, including 96
CPU runs, 52 malformed commands and 600000 randomized selector decisions
(seeds 1, 42 and 4294967295). The monitor saw 20856 decisions and 286 fast
entries with a decision pending. Each selector reported 47/47 lines and
142/144 branch points. Firmware C++ line and branch coverage was unavailable.
All 16 MT3 images passed static-only audits. Four-bank MT2 passed 15/15
and the host suite passed 58/58. With four banks, full_checked, fast
route and seed 27, disabling rotation or reusing eligibility on sleep hit
the simulation cycle limit. Returning before selection tripped the CPU
fatal check. These mutations were separate builds. No standalone byte
fuzzing or new formal proof was performed.

MT4 retained hardware readiness
--------------------------------

NXR-MT4-001 uses the RISCue MT4-001 experiment. Select
``-DRTOS_TARGET_ID=riscue-mt4`` in the MT3 build loop above, with a
fresh output directory. Use the matching RISCue experiments/mt4 tree.
The MT4 engine is single-hart privileged PLAIN simulation. It excludes
dynamic threads, SMP, user mode, synchronization, tickless operation
and watchdogs. The existing production scheduler is independent.

After seeding, the kernel publishes priorities and the initial ready set.
Sleep and exit affect the outgoing bank. Priorities change on the next
synchronous trap. Each timer interrupt publishes absolute logical time,
and hardware compares all deadlines in parallel. The unchecked port
reads the ready bits and updates only newly runnable thread descriptors.
It still handles the clock, drivers, accounting, stack guards and return.
The fixed yield path reuses the previous mask for bank validation. Only
the hardware supplies eligibility to the MT3 selector. The checked builds
also advance the software reference and validate masks and choices.

Use ``rtos::wait_external(timeout)`` only in an MT4 application thread.
A timeout of 1 through 2147483647 logical ticks arms the wait. Invalid
timeouts return false. True means the wait completed, either by timeout
or an ordinary external interrupt. The handler runs before the broadcast.
Check device state after waking. Earlier interrupts are not queued and
the fast vector never wakes waiters. See examples/mt2.cpp for both routes.

Measurements
~~~~~~~~~~~~

On NexRT base dcf11ec with MT4 changes and the local RISCue tree based
on 90a892f, the MT4 matrix passed 172/172 tests, including 96 firmware
runs with 2400 ordinary sleeps, 1354 tick updates and 24 event waits.
All 12 ordinary broadcasts reached an armed waiter. The other 12 waits
expired under fast routing. The MT3 controls passed 80/80 at 4 and 32
banks. Host tests passed 58/58. The RISCue MT4 README records the
standalone RTL coverage, seeds and mutation checks. Target C++ coverage
and FPGA timing remain unmeasured.

Use the paired build procedure above with targets riscue-mt3 and
riscue-mt4, 32 banks, seeds 1 through 24 and ``^full_normal_`` for
both. Same toolchain as the direct return experiment. Each build ran
31 workers, 9384 synchronous returns and 576 interrupts.

==========================  ==========  ==========
Mean simulated cycles              MT3         MT4
==========================  ==========  ==========
ECALL to return                 879.84      584.53
Normal pin to ACK               678.40      565.93
Whole workload               957659.13   816422.04
==========================  ==========  ==========

At four banks with seeds 27, 414 and 1057 on both routes, the full
workload averaged 568.12 versus 566.77 cycles per return. Mean ACK
increased from 194.01 to 197.01 cycles. The benefit depends on occupancy
and interrupt phase. No worst-case bound follows from these samples.

MT5 periodic clock and direct wake
----------------------------------

Use the MT4 simulation procedure with target ``riscue-mt5`` and the
matching RISCue MT5-001 overlay. NXR-MT5-001 is a draft, privileged
single-hart experiment. The clock captures the first compare and stride
at boot. It counts elapsed periods even in a masked region and publishes
them together when safe. The kernel consumes visible ticks on ordinary
traps. Timer dispatch still uses the kernel.

When an armed waiter wins nonrotating selection, ordinary MEIP can
redirect the processor to the masked continuation of ``wait_external``.
Budget the ordinary IRQ callback on every eligible receiver stack.
The callback must acknowledge the device before returning and obey
interrupt-context restrictions. The interrupted thread remains the
accounting owner through acknowledgement. The receiver reconciles the
broadcast before unmasking. Fast interrupts leave event waits untouched.

The four-bank comparison used Verilator 5.048 and Clang 19.1.1 with
RV32IM Zicsr, C++20, -O3 and loop and SLP vectorization enabled.
See the RISCue MT5 README for reproduction. The measured image disables
the software selection comparator. Each of seeds 1 through 24 challenges
an incumbent tie before eight higher-priority waits. These are mean
cycles from the asserted pin over 192 higher-priority waits per design.

===================================  =========  =========
Milestone                                  MT4        MT5
===================================  =========  =========
Receiver bank active                    884.76       4.54
First receiver retirement               892.76      12.76
Device acknowledgement                  278.76     254.76
Application store after wait return     962.76     694.76
===================================  =========  =========

MT4 acknowledges on the kernel stack before switching. MT5 retires
the wait continuation first. The application marker includes callback,
software bookkeeping and the application's ACK check. Observed peaks
were 987 and 719 cycles respectively. Across all 24 interrupts per run
mean ACK changed from 340.33 to 339.91 cycles. Mean ECALL return cost
rose from 580.96 to 612.96 cycles. Total workload means were 422855.50
and 422291.46 cycles. This comparison measures one controlled workload.
Physical clock frequency, worst-case response, target C++ coverage
and fault tolerance remain unmeasured.

MT6 direct timer wake from idle
-------------------------------

NXR-MT6-001 is an opt-in simulation on the paired ``experimental/mt6``
branches. Use target ``riscue-mt6`` with ``RISCUE_ROOT`` pointing to
the matching processor checkout. Keep ``experimental/hardware-scheduler``
as the MT5 baseline. See RISCue experiments/mt6/README.md for commands.

The processor can enter a masked sleep continuation directly from idle
when a timer expires. The continuation reads CSR 0x7d4 to reconcile
all simultaneous expiries before restoring interrupts. Later event
waiters remain blocked. A timeout leaves the external receiver CSR
clear. The checked builds compare the complete mask and selected task
with the software scheduler. The fixed privileged single-hart restrictions apply.

The timer monitor measures acceptance through first resumed instruction.
It excludes drain and the remaining work before sleep_for returns.
It cannot establish an application deadline or physical interrupt latency.

At the idle-only baseline bd2b457 the two-worker image recorded 48 qualifying wakes per
design over both routes and seeds 27, 414 and 1057. MT5 averaged 877.83
simulated cycles to first resumed retirement. Across the same cases
MT6 averaged 9.04. With all three application slots occupied and the
software oracle disabled, 48 wakes per design averaged 885.92 cycles
on MT5 and 9.00 on MT6. Across all 30 firmware runs per design, MT6
directly handled 249 of 249 qualifying timer entries. Total simulated
cycles were 13285269 on MT5 and 13275702 on MT6. The observed benefit
is specific to wake latency. See the RISCue MT6 README for the exact
coverage scope, constraints and verification commands.

MT6 busy preemption and hardware I/O
----------------------------------------

NXR-MT6-002 adds direct preemption when a newly expired masked sleeper
wins the rotating comparison. The interrupted task remains ready. The
receiver reconciles all expiries and checks the previous bank before
restoring MIE. An already-ready winner takes the ordinary kernel path.

In ordinary mode register handlers for lines 0 through 3 before start.
Hold levels until acknowledged. Round-robin hardware freezes the claim
at acceptance. Only line zero releases external waiters. Fast mode
dedicates line zero to the fast vector and masks the other inputs.

Use ``hardware_post(slot)`` and ``hardware_take(slot)`` for the four
initially empty counters. Slots 0 through 3 hold at most 255 tokens each.
Both operations return false on invalid slots or unavailable capacity.
The nonblocking forms are ISR safe. A positive timeout on a take is
task-only. If the first attempt fails it blocks once, with a deadline
at most INT32_MAX ticks ahead. An already published expiry wins over a
later release.

NXR-MT6-003 reserves a posted token for one matching sleeper in rotating
bank order. The hardware removes the timeout and marks that bank ready
at post retirement. The grantee consumes the reservation on resume.
Other callers cannot steal the token. Scheduling still uses task priority.
A higher-priority receiver preempts the posting task before post returns.
An ordinary interrupt schedules after the callback. While a semaphore
waiter is armed, external events use bank zero to account for all wakeups
before choosing the next bank. A hardware ready transition does not imply
that application code executes on that same edge.

Run the paired MT6 build with CTest filter ``^(io_|full_stress_)``.
The checked workload exercises timer preemption during a busy loop,
four competing held interrupts, timeout, token conservation and 64
successive task releases across all four counters. See RISCue
experiments/mt6/README.md for reproduction and measurement limits.

MT6.1 direct bank switching
---------------------------

NXR-MT6-004 enables direct dispatch in the experimental paired
``riscue-mt6`` build. The public ``yield()`` and ``hardware_post()``
interfaces are unchanged. The port keeps interrupts masked across
the switch and checks the incoming and outgoing guards before restoring
the caller's mask. Only an eligible parked task or the winning semaphore
grantee can resume directly. A suspended sender's result is private
to its bank. The ordinary kernel path handles other selections.

Use ``-DMT61_DIRECT=OFF`` for the earlier MT6 dispatcher. The paired
RISCue ``experiments/mt6/Benchmark.cs`` command compares those paths
with software scheduling and RAM context save, and with banked
software scheduling. ``-DMT_BENCH_BUSY=ON`` selects two continuously
runnable workers in the comparison firmware. The default workload
includes timed sleeps. See the RISCue MT6 README for the command,
measurement boundaries and simulation results.

MT6.2 resident bookkeeping
----------------------------

NXR-MT6-005 is enabled by default on the paired experimental target.
Use ``-DMT62=OFF`` to select MT6.1. No production port enables these
CSRs. The bank descriptor identifies the running thread, enforces
inclusive stack pointer bounds above the guard and counts active cycles.
The kernel retains sentinel checks. ``hardware_task_cycles()`` includes
stalled resident cycles and excludes kernel and fast interrupt cycles.
Timed semaphore takes consume their own hardware grant once. A timeout
returns false unless a grant actually won.

``hardware_mutex_lock()`` retries with yield and priority donation.
The one resident mutex is nonrecursive. Its holder must stay runnable
and call ``hardware_mutex_unlock()`` before returning. Unlock may
reschedule immediately. Recursive acquisition and nonowner release
return false. There is no owner-death recovery or timeout for this
experiment. Use the checked ``full_pi`` profile for a three-task example
and ``full_stress`` for timer, interrupt and semaphore contention.

The paired comparison writes exact acknowledgement histograms and
nearest-rank percentiles from 72 simulated interrupts per profile.
The p99 therefore equals the observed maximum. See the RISCue MT6
README for results, hardware assumptions and coverage limits.

MT6.3 firmware on MT6.2 hardware
--------------------------------

NXR-MT6-006 is part of the experimental paired build.
Select ``-DMT63=OFF`` to keep the MT6.2 firmware. Earlier MT6 options
also turn off this path. The RTL, bank state and CSR map are unchanged.

The ordinary external interrupt path specializes cause decoding when
no tick delta is pending. A tick advance still takes the full path.
Both stack guards keep all four volatile checks. The port reads
TIMEH, TIME and TIMEH again from the same RISCue mtime register and
retries across a high-word rollover. This requires the paired core.
The checked scheduler scans the queue once for a nonrotating decision.
It preserves order and uses live donor priorities. This oracle is
excluded from the ``full_stress_measured`` image. The application and
RTL assertions remain the same as ``full_stress``.

From the NexRT root run the independent selection test with Clang 19,
LLD, CMake, Ninja and qemu-system-riscv32 installed.

.. code-block:: bash

   set -eu
   test -d tests/mt63 && test -d "${TMPDIR:-/tmp}" || exit 1
   out=$(mktemp -d)
   test -d "$out"
   cmake -G Ninja -S tests/mt63 -B "$out"
   cmake --build "$out" -j 2
   ctest --test-dir "$out" -j 2 -V </dev/null

Each width runs 100000 decisions with xorshift32 initialized to
0x6331 plus the application slot count. Cases include idle and absent
incumbents, ties, empty ready sets, permutations and multiple donors.
QEMU exercises the RV32 C++ selector only. For the actual interrupt,
grant and register-bank paths use the paired Verilator runs in the
RISCue MT6 README. All reported performance units are simulated cycles.

MT6.4 timer and external interrupt collisions
--------------------------------------------------

NXR-MT6-007 is a paired experiment with RISCue MT6-007. The default
MT6 build now enables ``RTOS_MT64``. Set ``-DMT64=OFF`` on the paired
CMake build to reproduce MT6.3. Do not boot the new image on the older
core. Standalone and production targets keep the feature disabled.

During ordinary bank-zero timer handling, NexRT first reconciles time
and checks the interrupted stack. ``mt64_claim_late()`` then executes
``csrrwi rd,0x7e1,1`` with interrupts masked. A one result means the
controller has frozen one line in ``0x7d5``. Run its normal callback
before selecting a bank. Keep the timer's rotation decision and signal
external waiters only for source zero. No nested kernel stack or
additional timer charge is needed.

The poll has a finite window. An interrupt that synchronizes later
still requires ordinary MEIP service, so the device must keep its level
asserted until acknowledgement. A fast vector or direct timer handoff
does not merge an external callback. This is an experimental single
hart. See the RISCue MT6 README for collision tests and measured limits.

MT6.5 final claim before dispatch
----------------------------------

NXR-MT6-008 extends NXR-MT6-007 on matching RISCue MT6-008 hardware.
The default experimental pair now uses both windows. Set
``-DMT65=OFF`` to reproduce MT6.4. The production defaults remain off.

If the first timer poll missed, or a masked hardware yield fell back
to ECALL, NexRT executes ``csrrwi rd,0x7e2,1`` after accounting and
before selection. A successful poll consumes one enabled synchronized
source, uses the existing frozen claim register and runs its callback
in bank zero. The callback may change readiness, so even the cached
yield path must then run full dispatch. The existing accounting boundary
puts this late callback in the following accounting interval. It does
not change hardware residency counters. A blocking ECALL may still
owe a semaphore arm and cannot use this window.

Run the paired busy CTest cases ``collision_timer_late`` and
``collision_yield_late`` and the checked full stress profiles from
the RISCue MT6 README. The last poll still leaves a masked interval.
A device must hold its level through acknowledgement.

MT6.6 interrupt tail-chaining
-----------------------------

NXR-MT6-009 requires matching RISCue MT6-009 RTL. Use
``-DMT66=OFF`` to reproduce MT6.5. At boot, the experimental port
writes the aligned address of ``rtos_mt66_vector`` to CSR 0x7e3.
An ordinary final poll miss arms a single hardware continuation.
A pending external level may then divert the dispatch instruction
or an eligible MRET before a task executes. The latter path requires
a saved enabled interrupt mask or a known parked yield continuation.
Arbitrary masked task contexts cannot be interrupted at return.

The vector reloads sp from mscratch. Its entry reuses the external
handler with the frozen source and the stack check just completed
in bank zero. No task has run since that check. Time publication is
frozen in bank zero. The callback can wake waiters, so the kernel
makes a fresh selection. A read of 0x7e3 supplies the deferred rotation
bit. On an intercepted MRET the original selection and rank update
have already counted, so selection resumes without another rotation.
Dispatch counts include a consumed selection even when the target
executes no instructions. This port requires trusted static firmware.

Use the RISCue MT6 README to reproduce the paired busy and checked
tests. The optional MT66_CHECK_BUSY image enables the software picker
without using the synchronization-only preemption test in mt2.cpp.
The hardware adds no edge queue. Hold a request until acknowledgement.

MT6.7 ready snapshot
--------------------

NXR-MT6-010 replaces the MT4 mask read with CSRRW at 0x7e4 in
the paired experimental build. Bit 31 carries the same rotation
request as dispatch. All lower bits must be zero. The destination
register must be writable. The hardware returns the ready mask
unless the MT6.6 continuation takes over. This point precedes the
software readiness mirror and the hardware decision. A callback
therefore resumes with a new mask and the original rotation.
The ordinary 0x7ce read remains available to older firmware.

Run the paired busy build with CTest filter ^collision_ and repeat
with MT66_CHECK_BUSY enabled for the reference picker. Disable MT67
in CMake to build the earlier firmware. The cached yield path does
not sample readiness and retains its MT6.6 dispatch checkpoint.

MT6.8 stackless vector example
------------------------------

NXR-MT6-011 uses the existing dedicated fast bank for four distinct
entry addresses. Configure the paired MT6 build with -DMT68=ON,
build vector68 and run CTest with the expression ^(vector68_|group68_).
The separate vector68 image writes the aligned table base to 0x7e5.
The example places the source in t2, acknowledges through the shared
test mailbox and executes MRET. Its assembly uses PC-relative addressing
and private temporaries only. Each slot occupies eight RV32 instructions
including padding. Do not depend on a task stack, gp, tp or preserved
fast registers. No second fast handler can enter before return.

The mode applies to all four held levels. Use ordinary delivery for
semaphore posts, event waiters or any handler calling the kernel.
The test mailbox models acknowledgement, not a physical device driver.
Firmware must supply executable memory for the entire table. This is
a trusted PLAIN simulation experiment only.

MT6.9 fast semaphore posts
--------------------------

NXR-MT6-012 is a paired simulation profile. Enable MT68 and MT69
and build wake69, wake69_measured and full_stress69. Run CTest
with the filter ^(wake69|full_stress69). The first two images run
the same workload with and without the independent picker. The
ordinary route uses hardware_post in bank zero. The fast route
installs a 128-byte aligned table through 0x7e6. Each slot issues
one immediate post at 0x7d6 with operand 4 plus the frozen line,
increments the device mailbox and returns. No stack or kernel
services are available to the fast handler. Saturation stops this
experimental machine. It has no flow control for an unbounded burst.

This mode delays held requests during kernel work. A grant to the
winning masked sleeper resumes in sleep_for with interrupts masked.
The existing arrival code reconciles the ready bit, stack guards
and current thread before hardware_take consumes the reservation.
If direct return is unsafe or the incumbent wins, the hardware
enters bank zero with private cause 0x80000010 and a saved task PC.
The kernel reads the one-hot grant at 0x7d7 and performs a normal
nonrotating selection. No task ECALL instruction is skipped.
No-waiter posts increment the counter and return to the sender.

The first wake in each wake69 run tests incumbent retention. Later
wakes target a higher-priority receiver. WAKE measures pin assertion
through the application's observable store after hardware_take,
including its ACK check. Compare measured and checked images separately.
The wider stress image also checks retained tokens and task handoffs.
