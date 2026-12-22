Tang Nano 20K Z80 SoC
======================

The ``tang-nano-20k-z80`` target runs NexRT's single-hart Zilog Z80 port on a
synthesizable soft SoC built for the **Sipeed Tang Nano 20K**
(``GW2AR-LV18QN88C8/I7``, Gowin family ``GW2A-18C``) with USB-UART console output
over the onboard BL616 USB-to-serial bridge.

Hardware architecture
---------------------

* **CPU:** Vendored MIT-licensed TV80 synchronous Z80 core (``tv80s``,
  ``Mode = 0``, ``T2Write = 1``, ``IOWait = 1``) running directly from the
  onboard 27 MHz crystal oscillator (zero wait states).
* **Memory map (on-chip GW2A BSRAM, 64 KiB total):**

  * ``0x0000..0x7FFF``: 32 KiB synchronous ROM bank (``rom_lo.hex``).
  * ``0x8000..0xBFFF``: 16 KiB synchronous ROM bank (``rom_hi.hex``).
  * ``0xC000..0xFFFF``: 16 KiB synchronous RAM (``_stack_top = 0xFFF0``).

  ``ports/z80/link_tang20k.ld`` places vectors, code, constants, and the
  ``.data`` load image in the 48 KiB ROM; ``ports/z80/start.S`` copies ``.data``
  to RAM and zeroes ``.bss`` at reset.
* **UART:** 115200 baud 8N1 transceiver (``BAUD_DIV = 234``, 115385 baud actual,
  +0.16% error) with a 64-byte TX FIFO and 16-byte RX FIFO wired to the
  Tang Nano 20K USB-UART bridge.
* **Timer & IRQ controller:** 64-bit monotonic 27 MHz cycle counter with atomic
  latch and compare commit plus an IM 1 interrupt controller compatible with
  ``ports/z80/rtos_port.hpp``.

Tang Nano 20K pinout and LEDs
-----------------------------

Constraints live in ``boards/tang-nano-20k-z80/tang20k_z80.cst`` (Gowin EDA),
``tang20k_z80_oss.cst`` (``nextpnr-himbaechel``), and ``tang20k_z80.sdc``.

.. list-table:: Physical pin assignments (``LVCMOS33``)
   :header-rows: 1

   * - Signal
     - Pin
     - Notes
   * - ``clk``
     - ``4``
     - 27 MHz onboard oscillator (``BUFG``)
   * - ``uart_tx``
     - ``69``
     - FPGA TX to BL616 USB-UART bridge
   * - ``uart_rx``
     - ``70``
     - BL616 USB-UART bridge to FPGA RX
   * - ``btn_rst``
     - ``88``
     - Push button S1 (active-HIGH reset, debounced)
   * - ``btn_user``
     - ``87``
     - Push button S2 (active-HIGH user IRQ line 2, debounced)
   * - ``leds[0]``
     - ``15``
     - Active-LOW heartbeat (~1 Hz)
   * - ``leds[1]``
     - ``16``
     - Active-LOW UART TX activity
   * - ``leds[2]``
     - ``17``
     - Active-LOW UART RX activity or user LED bit 0
   * - ``leds[3]``
     - ``18``
     - Active-LOW test ``PASS`` (lit when port ``0x01`` written with ``0x00``)
   * - ``leds[4]``
     - ``19``
     - Active-LOW test ``FAIL`` (lit when port ``0x01`` written non-zero)
   * - ``leds[5]``
     - ``20``
     - Active-LOW CPU ``HALT`` indicator

I/O port map
------------

.. list-table:: Hardware I/O ports (``cpu_addr[7:0]``)
   :header-rows: 1

   * - Port
     - Access
     - Function
   * - ``0x00``
     - W / R
     - UART TX push / RX head byte (popped after read completes)
   * - ``0x01``
     - W / R
     - Test status latch (``0`` = PASS, non-zero = FAIL) / Board ID + status + S2
   * - ``0x02``
     - R
     - UART status: bit 0 TX ready, bit 1 TX idle, bit 2 RX valid, bit 3 TX full
   * - ``0x03``
     - R/W
     - User LED register (bits ``3:0``)
   * - ``0x10``
     - R
     - ``IRQ_CAUSE`` (``15`` = timer, ``16`` = external, ``0`` = none)
   * - ``0x11``
     - R/W
     - ``IRQ_CTRL`` (bit 0 timer enable, bit 1 external IRQ enable)
   * - ``0x12``
     - R/W
     - ``EXT_IRQ_ENABLE`` (bit 0 SW, bit 1 UART RX, bit 2 S2 button)
   * - ``0x13``
     - R/W
     - ``EXT_IRQ_PENDING`` (write ORs bits to software-pend)
   * - ``0x14``
     - W
     - ``EXT_IRQ_ACK`` (write-1-to-clear)
   * - ``0x20``
     - W
     - ``TIMER_LATCH`` (captures 64-bit counter atomically)
   * - ``0x20..0x27``
     - R
     - ``TIMER_NOW[0..7]`` (little-endian)
   * - ``0x28..0x2F``
     - W
     - ``TIMER_CMP[0..7]`` (writing ``0x2F`` commits compare atomically)
   * - ``0x28``
     - R
     - ``TIMER_STATUS`` (bit 0 armed, bit 1 pending)

Interactive bench firmware
--------------------------

Preset ``tang20k-z80-hwtest`` builds ``examples/z80_tang20k.cpp`` with
``RTOS_MAX_THREADS=8`` and ``RTOS_LOGGING=ON`` (9 threads total including idle),
streaming output through NexRT's zero-heap queued ``rtos::Logger::printf``
drained by a priority-6 UART worker thread. Each round checks ``.data``
ROM-to-RAM copy (first boot), ROM write protection, 8 external IRQ line 0
software pend/ack pulses, callee ``IX`` and live IRQ register/shadow canaries
(positive and 3 negative probes), ``PreemptLock``, ``AtomicU32``, 4 repeated
priority-inheritance bursts under an active medium-priority CPU hog, contended
2-producer/1-consumer FIFO (320 messages/round) + mutex-protected 256-byte
XOR-verified shared buffer, mid-flight ``rtos::set_priority()`` rotation between
``prod0`` and ``prod1``, 96-round ``ping``/``pong`` semaphore handoff, 8
multi-mode direct notifications (``overwrite``, ``set_bits``, ``increment``),
concurrent worker logging, 64-bit timer monotonicity, logger integrity,
integer (zero-float) CPU usage percentages (cumulative, window/round, and
per-thread), and stack guards/watermarks across all 9 threads.

After printing ``TANG20K_Z80_PASS`` and lighting LED3, it enters continuous
soak mode (250 ms cadence, printing compact ``[SOAK #N]`` lines with round and
cumulative CPU% and a full 9-thread snapshot every 5 rounds) with USB-UART
commands (consuming observed IRQ bits via ``EventClear::yes`` so keystrokes and
button presses never latch and starve soak):

* ``p``: pause or resume continuous soak mode (``SOAK=PAUSED`` / ``SOAK=RUNNING``).
* ``r`` (or pressing **S2** on Tang Nano 20K / **S1** on Tang Primer 20K Dock):
  re-run the full verbose suite (prints ``TANG20K_Z80_RERUN_PASS``).
* ``s``: print live ``rtos::snapshot()`` metrics, CPU usage, logger stats, and stack watermarks.
* ``l``: toggle user LED bit 0 (LED2).
* ``h`` or ``?``: show command help.

Tang Primer 20K Dock variant
----------------------------

For the SO-DIMM **Sipeed Tang Primer 20K Dock**
(``GW2A-LV18PG256C8/I7``, Gowin family ``GW2A-18C``), wrapper
``rtl/z80_tang20k/tang_primer_20k_z80_top.sv`` instantiates ``tang20k_z80_top``
with ``BTN_ACTIVE_LOW = 1'b1``. Constraints, pre-packed ``tang20k-z80-hwtest``
ROM images, ``tang_primer_20k_z80.gprj``, and ``build_gowin.tcl`` live in
``boards/tang-primer-20k-z80/``.

.. list-table:: Tang Primer 20K Dock pin assignments
   :header-rows: 1

   * - Signal
     - Pin
     - I/O standard
     - Notes
   * - ``clk``
     - ``H11``
     - ``LVCMOS33``
     - 27 MHz oscillator (``GCLKT_0``, Bank 0)
   * - ``uart_tx``
     - ``M11``
     - ``LVCMOS33``
     - FPGA TX to BL702 USB-UART bridge (Bank 2)
   * - ``uart_rx``
     - ``T13``
     - ``LVCMOS33``
     - BL702 USB-UART bridge to FPGA RX (Bank 2)
   * - ``btn_rst``
     - ``T10``
     - ``LVCMOS33``
     - Dock push button **S0** (active-LOW reset, ``PULL_MODE=UP``, ``SI``/``D2``)
   * - ``btn_user``
     - ``T3``
     - ``LVCMOS15``
     - Dock push button **S1** (active-LOW user IRQ line 2, Bank 4 1.5 V DDR3 bank)
   * - ``leds[0]``
     - ``C13``
     - ``LVCMOS33``
     - Active-LOW heartbeat (~0.8 Hz, ``DONE`` dual-purpose pin)
   * - ``leds[1]``
     - ``A13``
     - ``LVCMOS33``
     - Active-LOW UART TX activity (``READY`` dual-purpose pin)
   * - ``leds[2]``
     - ``N16``
     - ``LVCMOS33``
     - Active-LOW UART RX activity or user LED bit 0
   * - ``leds[3]``
     - ``N14``
     - ``LVCMOS33``
     - Active-LOW test ``PASS`` (solid ON)
   * - ``leds[4]``
     - ``L14``
     - ``LVCMOS33``
     - Active-LOW test ``FAIL``
   * - ``leds[5]``
     - ``L16``
     - ``LVCMOS33``
     - Active-LOW CPU ``HALT`` indicator

Because ``T10``, ``A13``, and ``C13`` share configuration pins, builds enable
``MSPI``, ``SSPI``, ``READY``, and ``DONE`` as regular GPIO (handled
automatically by ``boards/tang-primer-20k-z80/build_gowin.tcl`` and the
``tang_primer_20k_z80_bitstream`` CMake target).

Build, simulate, and flash
--------------------------

.. code-block:: sh

   # 1. Build host tools and Verilator RTL simulators (OSS CAD Suite on PATH)
   cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Debug \
     -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
     -DRTOS_Z80_SIMULATION=ON
   cmake --build build/host
   ctest --test-dir build/host -R 'z80_tang.*verilator' --output-on-failure

   # 2. Build Tang 20K Z80 firmware, pack ROM hex images, and run checks
   cmake --preset tang20k-z80-hwtest \
     -DRTOS_PREBUILT_NATIVE_TOOLS=$PWD/build/host/native-tools
   cmake --build --preset tang20k-z80-hwtest
   cmake --build --preset tang20k-z80-hwtest --target static_contract_check

   # 3. Synthesize, place-and-route (27 MHz), and pack bitstream (.fs)
   cmake --build --preset tang20k-z80-hwtest --target tang20k_z80_bitstream
   cmake --build --preset tang20k-z80-hwtest --target tang_primer_20k_z80_bitstream

   # 4. Flash to Tang Nano 20K or Tang Primer 20K Dock (SRAM, or flash with -f)
   openFPGALoader -b tangnano20k build/tang20k-z80-hwtest/tang20k_z80.fs
   openFPGALoader -b tangprimer20k build/tang20k-z80-hwtest/tang_primer_20k_z80.fs
   # openFPGALoader -b tangprimer20k -f build/tang20k-z80-hwtest/tang_primer_20k_z80.fs

   # 5. Open USB-UART console at 115200 8N1 (pick the second BL616/BL702 ttyUSB/ttyACM)
   tio -b 115200 /dev/ttyUSB1

For Gowin EDA or standalone OSS CAD Suite builds (without CMake/LLVM-Z80),
``boards/tang-nano-20k-z80/rom_lo.hex`` and ``rom_hi.hex`` (and the matching
copies under ``boards/tang-primer-20k-z80/``) hold the default pre-packed
``tang20k-z80-hwtest`` ROM images so both ``.gprj`` projects build out of the
box. On the Primer 20K Dock, run ``gw_sh build_gowin.tcl`` inside
``boards/tang-primer-20k-z80/`` to apply the required dual-purpose pin options.
Presets ``tang20k-z80-nano`` and ``tang20k-z80-stress`` pack the corresponding
Z80 demo images for the same SoC.

Verification boundary
---------------------

Automated checks run end-to-end Verilator RTL simulation of the compiled ROM
images (including real 115200 8N1 serial framing, RX injection, user IRQ, and
reset across both active-HIGH and active-LOW button polarities),
``Rtos.Tools`` static-storage/constructor audits, and Yosys +
``nextpnr-himbaechel`` + ``gowin_pack`` timing/bitstream generation for both
boards. Physical board bring-up is completed by flashing ``tang20k_z80.fs`` or
``tang_primer_20k_z80.fs`` onto the target board and opening the USB-UART
console.
