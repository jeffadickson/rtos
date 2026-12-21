Single-hart Zilog Z80 simulation port
=====================================

The ``z80-sim`` target executes NexRT's real C++20 kernel on a single Zilog Z80
core (``RTOS_CPU_COUNT=1``, ``RTOS_MULTIPROCESSING=up``) built with the
LLVM-Z80 ELF toolchain (``clang++ --target=z80`` and ``ld.lld``) and simulated
at T-state granularity using ``libz80ex`` via ``sim/z80/z80_machine.cpp``.

Hardware contract and scope
---------------------------

* **Single-hart only:** SMP, hardware protection/MPU, user mode, and the
  hardware scheduler peripheral are statically rejected.
* **Reentrant frames:** ``cmake/z80-toolchain.cmake`` disables LLVM-Z80's
  default static frame allocator (``-Xclang -target-feature -Xclang -static-frame``
  and ``-mllvm --z80-static-frames=false``) so preempted threads and interrupt
  handlers keep isolated frames on their own stacks.
* **CMOS Z80 interrupt-mask contract:** ``mask_interrupts()`` reads ``IFF2`` via
  ``LD A, I`` before issuing ``DI``. This requires CMOS Z80 behavior without the
  original NMOS ``LD A, I`` interrupt-during-instruction ``P/V`` erratum.
* **Memory map:** ``ports/z80/link.ld`` places vectors at ``0x0000``, code and
  read-only data immediately after, writable ``.data`` and 16-byte-aligned
  ``.bss`` next, and the bootstrap/trap stack growing down from ``_stack_top``
  (``0xFFF0``). Runtime constructor sections (``.init_array``, ``.preinit_array``,
  ``.fini_array``) fail linking even under ``--gc-sections``.
* **No hardware qualification:** Simulation runs verify the port contract inside
  ``libz80ex`` only; physical Z80 silicon timing, bus wait states, and external
  peripheral drivers remain separate bring-up work.

Saved-frame ABI (24 bytes)
--------------------------

.. list-table:: 12 little-endian 16-bit words pushed by ``ports/z80/context.S``
   :header-rows: 1

   * - Byte offset
     - Saved state
   * - ``+0``
     - ``saved_iff`` (``0`` = keep masked on ``RETI``, ``1`` = ``EI; RETI``)
   * - ``+2``
     - ``HL'``
   * - ``+4``
     - ``DE'``
   * - ``+6``
     - ``BC'``
   * - ``+8``
     - ``AF'``
   * - ``+10``
     - ``IY``
   * - ``+12``
     - ``IX``
   * - ``+14``
     - ``HL``
   * - ``+16``
     - ``DE``
   * - ``+18``
     - ``BC``
   * - ``+20``
     - ``AF``
   * - ``+22``
     - ``PC`` (pushed by ``RST 0x30`` or IM 1 interrupt acknowledge)

Synchronous yield/block uses ``RST 0x30`` (cause ``11``) with interrupts masked;
IM 1 (``0x0038``) reads the board cause port for timer ticks (``15``) and
external interrupts (``16``). ``initialize_context()`` initializes ``saved_iff``
to ``1`` and ``PC`` to ``rtos_entry``.

Virtual board I/O port map
--------------------------

.. list-table:: I/O ports implemented in ``sim/z80/z80_machine.cpp``
   :header-rows: 1

   * - Port
     - Access
     - Function
   * - ``0x00``
     - W
     - Console UART TX byte
   * - ``0x01``
     - W
     - Simulation exit with status byte (``0`` = pass)
   * - ``0x10``
     - R
     - ``IRQ_CAUSE`` (``15`` = timer, ``16`` = external, ``0`` = none)
   * - ``0x11``
     - R/W
     - ``IRQ_CTRL`` (bit 0 = timer enable, bit 1 = external enable)
   * - ``0x12``
     - R/W
     - ``EXT_IRQ_ENABLE`` (lines 0..7)
   * - ``0x13``
     - R/W
     - ``EXT_IRQ_PENDING`` (write ORs bits to software-pend)
   * - ``0x14``
     - W
     - ``EXT_IRQ_ACK`` (write-1-to-clear)
   * - ``0x20``
     - W
     - ``TIMER_LATCH`` (copies 64-bit monotonic counter atomically)
   * - ``0x20..0x27``
     - R
     - ``TIMER_NOW[0..7]`` (latched counter bytes, little-endian)
   * - ``0x28..0x2F``
     - W
     - ``TIMER_CMP[0..7]`` (writing byte 7 commits compare atomically)
   * - ``0x28``
     - R
     - ``TIMER_STATUS`` (bit 0 = armed, bit 1 = pending)

Build, audit, and simulation
----------------------------

.. code-block:: sh

   cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Debug \
     -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
     -DRTOS_Z80_SIMULATION=ON
   cmake --build build/host
   ctest --test-dir build/host --output-on-failure

   cmake --preset z80-stress \
     -DZ80_TOOLCHAIN_ROOT=/path/to/llvm-z80 \
     -DNXR_Z80_MACHINE_EXECUTABLE=$PWD/build/host/nexrt_z80_machine \
     -DRTOS_PREBUILT_NATIVE_TOOLS=$PWD/build/host/native-tools
   cmake --build --preset z80-stress
   cmake --build --preset z80-stress --target z80_sim_run
   cmake --build --preset z80-stress --target static_contract_check

Presets ``z80-nano``, ``z80-stress``, and ``z80-stress-tickless`` run the
C# Native AOT runner ``NexRT.Z80Sim`` across timer scales ``1``, ``2``, and
``3``, preserving logs, SHA-256 digests, and ``PASS.txt`` under
``build/<preset>/runs/``.
