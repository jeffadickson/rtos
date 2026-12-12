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
