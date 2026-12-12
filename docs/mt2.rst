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
