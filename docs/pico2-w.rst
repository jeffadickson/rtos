Raspberry Pi Pico 2 W (RP2350 + CYW43439)
===========================================

NexRT supports the Raspberry Pi Pico 2 W (``pico2-w-rp2350``) as a bare-metal,
zero-heap ARMv8-M Mainline (dual Cortex-M33) platform with PIO-driven CYW43439
Wi-Fi and Bluetooth LE, USB-CDC + UART0 console multiplexing, DMA, and QSPI
flash ``JournalFs`` storage.

All kernel, driver, network, BLE, and firmware-download buffers are statically
allocated. The Infineon CYW43439 Wi-Fi and Bluetooth firmware blobs reside in
XIP Flash ``.rodata`` rather than SRAM.

Memory map
----------

.. list-table:: RP2350 linker layout (``ports/pico2-w/link.ld``)
   :header-rows: 1
   :widths: 24 22 18 36

   * - Region
     - Origin
     - Size
     - Purpose
   * - ``FLASH``
     - ``0x10000000``
     - 3584 KiB
     - RP2350 ``IMAGE_DEF``, vectors, ``.text``, ``.user_text`` (4 KiB aligned),
       CYW43439 blobs in ``.rodata``, and ``.data``/``.time_critical`` LMA
   * - ``JOURNAL_FLASH``
     - ``0x10380000``
     - 512 KiB
     - Persistent ``rtos::storage::JournalFs`` partition (top 512 KiB of 4 MiB QSPI)
   * - ``RAM``
     - ``0x20000000``
     - 520 KiB
     - ``.time_critical`` RAM-executed flash lockout/BootROM routines, ``.data``,
       ``.bss``, thread stacks, and dual-core boot stacks

Build presets
-------------

Three CMake presets cover all NexRT capabilities across SMP and protected modes:

.. list-table:: Pico 2 W presets
   :header-rows: 1
   :widths: 20 14 14 52

   * - Preset
     - Cores
     - Radio
     - Scope
   * - ``pico2w-nano``
     - 1 (UP)
     - Off
     - Minimal baseline firmware footprint (``examples/pico2w_nano.cpp``).
   * - ``pico2w-protected``
     - 1 (UP)
     - On
     - ARMv8-M PMSAv8 MPU isolation, ``RTOS_USER_MODE``, ``RTOS_USER_IO``,
       ``RTOS_TICKLESS``, CYW43439 Wi-Fi + BLE, USB-CDC, DMA, and Flash backend
       (``examples/pico2w_protected.cpp``).
   * - ``pico2w-full``
     - 2 (SMP)
     - On
     - Dual-core SMP with all SMP-compatible NexRT modules, CYW43439 Wi-Fi AP/STA,
       BLE 5.x GATT peripheral, USB-CDC + UART0 console, DMA, and ``JournalFs``
       (``examples/pico2w_full.cpp``).

Measured footprints (``arm-none-eabi-gcc`` 13.2.1, ``-Os``):

.. list-table:: RP2350 Flash, SRAM, and UF2 sizes
   :header-rows: 1
   :widths: 18 16 18 16 16 16

   * - Preset
     - ELF ``text+data``
     - Static SRAM (``tc+data+bss``)
     - Boot stacks
     - ``demo.bin``
     - ``demo.uf2``
   * - ``pico2w-nano``
     - 4,404 B (0.12%)
     - 3,600 B (0.7%)
     - 4,096 B
     - 4,408 B
     - 9,728 B (19 blk)
   * - ``pico2w-protected``
     - 289,048 B (7.9%)
     - 36,236 B (6.8%)
     - 8,192 B
     - 289,204 B
     - 579,072 B (1,131 blk)
   * - ``pico2w-full``
     - 359,052 B (9.8%)
     - 69,796 B (13.1%)
     - 8,192 B
     - 359,056 B
     - 718,848 B (1,404 blk)

Percentages are relative to the 3,584 KiB firmware ``FLASH`` partition and
520 KiB ``RAM`` region. CYW43439 firmware blobs stay in XIP Flash ``.rodata``
(``wb43439A0_7_95_49_00_firmware``: 231,077 B at ``0x10016284``;
``cyw43_btfw_43439``: 6,970 B at ``0x1004E988``).

Build and audit commands (requires ``arm-none-eabi-gcc`` and ``.NET SDK``):

.. code-block:: sh

   cmake --preset pico2w-nano && cmake --build --preset pico2w-nano
   cmake --preset pico2w-protected && cmake --build --preset pico2w-protected
   cmake --preset pico2w-full && cmake --build --preset pico2w-full
   cmake --build --preset pico2w-full --target static_contract_check

Each build runs ``Rtos.Tools audit`` (no-heap, no-constructor, no-libc-allocator
checks) and emits ``demo.bin`` plus ``demo.uf2`` via ``Rtos.Tools uf2``.

Architecture highlights
-----------------------

* **CPU & interrupts** (``ports/pico2-w/``): 150 MHz ``PLL_SYS`` from 12 MHz XOSC,
  48 MHz ``PLL_USB``, 1 MHz ``TIMER0`` coherent 64-bit timebase, ``ALARM0``/``ALARM1``
  per-core ticks, ``BASEPRI=0x80`` critical sections, ``SIO_IRQ_BELL`` (IRQ 26) IPIs,
  and ``SIO_IRQ_FIFO`` (IRQ 25, priority ``0x40``) SMP flash lockout.
* **CYW43439 Wi-Fi + BLE** (``drivers/pico2w/``): RP2350 ``PIO0`` SM0 gSPI at
  25 MHz with DMA channels 0/1 (pins WL_REG_ON=23, WL_DATA=24, WL_CS=25, WL_CLK=29).
  ``cybt_shared_bus.c`` is patched to use static buffers instead of ``cyw43_malloc``.
* **IPv4 / HTTP stack** (``drivers/pico2w/net_stack.cpp``): portable, host-testable
  zero-heap ARP, IPv4, ICMP Echo, DHCP server and client, and 4-slot TCP port 80
  driving ``rtos::web::Session`` and ``JsonWriter`` (``/`` and ``/api/status.json``).
* **BLE 5.x GATT peripheral** (``drivers/pico2w/ble_stack.cpp``): portable,
  host-testable HCI initialization, connectable advertising as ``NexRT-Pico2W``,
  disconnect re-advertising, and custom GATT service ``0xFFE0`` (LED write
  characteristic ``0xFFE1`` / handle ``0x0013``; telemetry read characteristic
  ``0xFFE2`` / handle ``0x0015``).
* **Storage & DMA** (``drivers/pico2w/rp2350_flash.cpp``, ``rp2350_dma.cpp``):
  ``.time_critical`` BootROM QSPI erase/program with Core 1 FIFO lockout and
  ``rtos::dma::Backend`` on DMA channels 2..15.
* **Console** (``drivers/pico2w/rp2350_usb_cdc.cpp``, ``rp2350_hw.cpp``):
  multiplexed UART0 (GPIO0/1, 115200 8N1) and zero-heap USB 1.1 CDC-ACM
  (``VID=0x2E8A``, ``PID=0x000A``).

Flashing (RP2350 UF2)
---------------------

``Rtos.Tools uf2`` emits standard 512-byte UF2 blocks targeting ``0x10000000``
with family ID ``0xE48BFF59`` (``RP2350_ARM_S``) and prepends the RP2350-E10
errata block (``ABSOLUTE_FAMILY_ID=0xE48BFF57`` with ``0xEF`` fill and extension
tag ``0x9957E304``).

1. Hold **BOOTSEL** on the Pico 2 W while plugging it into USB.
2. Copy ``build/pico2w-full/demo.uf2`` to the mounted ``RP2350`` mass-storage drive.
3. Connect to the USB-CDC serial port at 115200 baud (or UART0 on GPIO0/GPIO1).
4. Join the ``NexRT-Pico2W`` Wi-Fi AP and open ``http://192.168.4.1/`` (or
   ``/api/status.json``), and scan for BLE device ``NexRT-Pico2W``.

Verification status
-------------------

Cross-builds, ``Rtos.Tools audit``, ``static_contract_check``, UF2 container
validation, and host unit tests (``pico2w_stacks_test``) run in the Linux
build environment. Physical Raspberry Pi Pico 2 W hardware testing remains a
separate qualification step.
