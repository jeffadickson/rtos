ESP32-S3 (Xtensa LX7) Dual-Core SMP Port
========================================

NexRT supports the Espressif ESP32-S3 (dual Xtensa LX7, ``esp32-s3-lx7``) as a
bare-metal, zero-heap firmware target cross-compiled with Espressif GCC
(``xtensa-esp32s3-elf-gcc`` ``esp-15.2.0_20251204``). All kernel, stack, OSI,
and network/BLE buffers are statically allocated at boot and checked by
``Rtos.Tools audit`` and ``static_contract_check``.

Status and verification scope
-----------------------------

* Cross-compilation, zero-heap audit, 9/9 static contract checks, host OSI
  unit tests, and ``0xE9`` ROM image header validation run on Linux CI / VM.
* Physical ESP32-S3 DevKit / module bring-up (USB-Serial-JTAG, UART0, Core 1
  SMP boot, SYSTIMER jitter, and optional Espressif binary radio blob binding)
  remains hardware-validation work outside this VM.

Memory map (internal SRAM, zero-cache-miss boot)
------------------------------------------------

``ports/esp32-s3/link.ld`` places executable vectors and code in internal IRAM
and constant data, initialized data, zero-initialized storage, and dual boot
stacks in internal DRAM:

.. list-table::
   :header-rows: 1
   :widths: 20 20 14 46

   * - Region
     - Origin
     - Length
     - Contents
   * - ``IRAM`` (rx)
     - ``0x40374000``
     - 176 KiB
     - 1 KiB-aligned ``_xt_vectors``, ``.literal``, ``.text``
   * - ``DRAM`` (rw)
     - ``0x3FCB0000``
     - 192 KiB
     - ``.rodata``, ``.data``, ``.bss``, Core 0 + Core 1 boot stacks

The linker script asserts empty ``.init_array``, ``.preinit_array``, and
``.fini_array`` sections and verifies that ``_bss_end`` never overlaps the
dual boot stack reserve (``2 * __boot_stack_bytes``).

Xtensa Windowed ABI port
------------------------

``ports/esp32-s3/`` implements:

* ``start.S``: Core 0 ``_start`` and Core 1 ``esp32s3_core1_entry`` configuring
  ``PS=0x00040023`` (``WOE=1``, ``UM=1``, ``INTLEVEL=3``), ``WINDOWBASE=0``,
  ``WINDOWSTART=1``, ``VECBASE=_xt_vectors``, ``.bss`` zeroing, and
  ``esp32s3_early_init`` (disables RTC WDT, Super WDT, and TIMG0/TIMG1 WDTs).
* ``context.S``: 1 KiB-aligned exception vectors (``WindowOverflow4/8/12``,
  ``WindowUnderflow4/8/12``, high-level handlers, ``KernelExceptionVector``,
  ``UserExceptionVector``, ``DoubleExceptionVector``), 144-byte saved thread
  frames, full 64-register window spill before ``rtos_trap``, per-CPU kernel
  stack switch, ``syscall`` yield (``PC += 3``, cause ``1``), and Level-1 IRQ
  dispatch (``0x80000000 | irq_line``).
* ``rtos_port.hpp``: ``PRID`` bit 13 core identity, ``rsil 3`` / ``wsr ps``
  critical sections, 16 MHz 52-bit ``SYSTIMER`` ``UNIT0`` counter with
  per-core ``TARGET0``/``TARGET1`` alarm comparators, ``FROM_CPU_INTR0/1`` SMP
  IPIs via the Interrupt Matrix, and ``waiti 0`` idle.
* ``canaries.S`` and ``fault.cpp``: Windowed-register / live-IRQ survival
  canaries (positive + negative probes) and raw UART0 + USB-Serial-JTAG fault
  dumps (clearing ``EXCM`` with ``INTLEVEL=7`` and safe SP before calling C++).

Zero-heap Wi-Fi and Bluetooth OSI adapter
-----------------------------------------

``drivers/esp32s3/esp_wifi_ble_osi.hpp`` and ``esp_wifi_ble_osi.cpp`` provide
a portable, host-testable static adapter exposing ``WifiOsiTable`` (version 9,
magic ``0xDEADBEAF``) and ``BtOsiTable`` (version ``0x00010002``) backed purely
by boot-static pools:

* Static slabs: ``64 B × 16`` (1,024 B), ``256 B × 8`` (2,048 B), and
  ``1,600 B × 8`` (12,800 B) — zeroed on every allocation, zero ``malloc`` /
  ``free``, tracked exhaustion counters.
* Static synchronization/IPC slots: 8 semaphores, 8 mutexes, 4 FIFO queues
  (512 B ring storage each), and 4 event groups bridged directly to NexRT
  ``Semaphore``, ``Mutex``, and ``EventFlags``.

On top of the OSI layer, ``esp32s3-full`` links the portable zero-heap
``pico2w::NetStack`` (IPv4/ARP/ICMP/DHCP/TCP/HTTP) and ``pico2w::BleStack``
(BLE 5.x HCI + Advertising + GATT peripheral server) and exercises them in
loopback self-tests. Binding Espressif's closed-source Wi-Fi/BLE PHY blobs
directly to ``WifiOsiTable``/``BtOsiTable`` is planned local hardware work.

Presets
-------

.. list-table::
   :header-rows: 1
   :widths: 18 14 68

   * - Preset
     - Topology
     - Scope
   * - ``esp32s3-nano``
     - 1 core UP
     - Minimal baseline (``examples/esp32s3_nano.cpp``): 2 worker threads +
       idle over UART0/USB-Serial-JTAG; BSP/sync/optional modules off.
   * - ``esp32s3-full``
     - 2 cores SMP
     - Full SMP-compatible suite (``examples/esp32s3_full.cpp``): Core 0/1
       workers, CPU% telemetry, Xtensa canaries, sync, PollSet, ThreadPool,
       FixedPool, WorkQueue, Barrier, RM, EpochClock, Boot/Health, Watchdog,
       Topic, TraceRing, Monitor, ScriptVm, Cameo.Embed, ELF32 loader, AMP,
       ESP32-S3 OSI, NetStack/BleStack loopback, and interactive CLI.

Measured footprints
-------------------

Measured with ``xtensa-esp32s3-elf-gcc`` ``esp-15.2.0_20251204`` (``-Os``,
C++26, ``-mlongcalls -mtext-section-literals``):

.. list-table::
   :header-rows: 1
   :widths: 18 16 16 18 16 16

   * - Preset
     - IRAM (``/176 KiB``)
     - Static DRAM
     - DRAM w/ boot stacks (``/192 KiB``)
     - ``size`` (``text/data/bss``)
     - ``demo.esp32s3.bin``
   * - ``esp32s3-nano``
     - 4,916 B (2.7%)
     - 5,520 B
     - 9,616 B (4.9%)
     - ``5060 / 0 / 5376``
     - 5,136 B
   * - ``esp32s3-full``
     - 80,564 B (44.7%)
     - 68,496 B
     - 76,688 B (39.0%)
     - ``86796 / 20708 / 41520``
     - 107,600 B

* ``esp32s3-nano``: ``.vectors=976 B``, ``.text=3,940 B``, ``.rodata=144 B``,
  ``.data=0 B``, ``.bss=5,376 B``, dual boot stack reserve ``2 × 2,048 B``.
* ``esp32s3-full``: ``.vectors=976 B``, ``.text=79,588 B``, ``.rodata=6,232 B``,
  ``.data=20,708 B``, ``.bss=41,520 B`` (incl. 36 B alignment padding), dual
  boot stack reserve ``2 × 4,096 B``.
* ``web_link_probe.elf`` (``esp32s3-full``): ``text=21696, data=3312, bss=112``
  (zero-heap audit passed).
* ``static_contract_check`` on ``esp32-s3-lx7``: **9/9 passed**.

Building and flashing
---------------------

``tools/Rtos.Tools/EspImageBuilder.cs`` converts ``demo.elf`` into a flashable
ESP32-S3 ROM image (``demo.esp32s3.bin``) with magic ``0xE9``, ``chip_id=0x0009``,
``spi_mode=2`` (DIO), ``spi_speed_size=0x20`` (40 MHz / 4 MB), XOR checksum
seeded with ``0xEF``, 16-byte alignment, and appended 32-byte SHA-256 footer.

.. code-block:: sh

   cmake --preset esp32s3-nano
   cmake --build --preset esp32s3-nano --target demo

   cmake --preset esp32s3-full
   cmake --build --preset esp32s3-full --target demo web_link_probe
   cmake --build --preset esp32s3-full --target static_contract_check

   # Flash locally to an ESP32-S3 board over USB-Serial-JTAG / UART0:
   esptool --chip esp32s3 --baud 460800 write_flash 0x0 build/esp32s3-full/demo.esp32s3.bin

Interactive serial commands on ``esp32s3-full`` (115200 8N1 UART0 or native
USB-Serial-JTAG): ``help``, ``status``, ``snap``, ``osi``, ``test``, and
``monitor <cmd>``.
