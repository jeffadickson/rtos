Multicore Boards (MCXN947, i.MX RT1180, LP-AM243, ESP32-P4)
============================================================

Overview
--------

This chapter documents four additional bare-metal NexRT multicore board ports
(five firmware targets), all built without heap allocation or runtime C++
constructors and verified against ``Rtos.Tools audit`` and the 9-check
``static-contract`` suite.

Targets and Memory Maps
-----------------------

.. list-table:: Board memory maps and peripherals
   :header-rows: 1
   :widths: 18 18 28 36

   * - Target ID
     - CPU / Clock
     - Memory Map (Linker)
     - Timers, IPC, Console & Networking
   * - ``frdm-mcxn947``
     - Dual Cortex-M33 @ 150 MHz
     - Flash ``0x00000000`` (2 MiB), SRAM0 ``0x20000000`` (416 KiB)
     - ``OSTIMER0`` (Gray-coded), ``MAILBOX`` IPI (IRQ 54), ``LPUART4``, ``ENET_QOS``
   * - ``imxrt1180-cm33``
     - Cortex-M33 @ 300 MHz
     - ITCM ``0x1FFE0000`` (128 KiB), DTCM ``0x30000000`` (128 KiB), ``OCRAM2_AMP`` ``0x30500000`` (64 KiB)
     - ``GPT1`` (240 MHz), ``MU1_MUA``, ``LPUART1``, NETC 5-port 1G TSN / EtherCAT
   * - ``imxrt1180-cm7``
     - Cortex-M7 @ 800 MHz
     - ITCM ``0x00000000`` (256 KiB), DTCM ``0x20000000`` (256 KiB), ``OCRAM2_AMP`` ``0x20500000`` (64 KiB)
     - ``GPT1`` (240 MHz), ``MU1_MUB``, ``LPUART1``, peer AMP core
   * - ``am243x-r5f``
     - Dual Cortex-R5F @ 800 MHz (R5FSS0)
     - ATCM ``0x00000000`` (64 KiB), BTCM ``0x41010000`` (64 KiB), MSRAM ``0x70000000`` (2 MiB total; 512 KiB window)
     - ``GTC0`` (200 MHz), ``DMTIMER0/1`` (IRQs 152/153), TI VIM, ``MAILBOX0``, 16550 ``UART0``, ``CPSW3G`` / ``PRU_ICSSG0`` / M4F AMP
   * - ``esp32-p4-rv32``
     - Dual RV32IMAC @ 400 MHz
     - ``HP_L2MEM`` ``0x4FF20000`` (560 KiB linked), PSRAM window ``0x48000000`` (32 MiB)
     - 16 MHz ``SYSTIMER``, CLIC, ``HP_SYS`` ``FROM_CPU`` IPIs, ``UART0`` + USB-Serial-JTAG, ESP-Hosted ESP32-C6 Wi-Fi 6 / BLE 5.4

AMP and SMP Notes
-----------------

* **FRDM-MCXN947**: Supports ``1/up`` (``mcxn947-nano``) and ``2/smp`` (``mcxn947-full``). Core 0 publishes Core 1's vector table address in ``SYSCON->CPBOOT`` and releases ``CPU1RSTEN`` in ``SYSCON->CPUCTRL``.
* **i.MX RT1180**: Built as two paired single-core AMP images (``imxrt1180-cm33-full`` and ``imxrt1180-cm7-full``) communicating through ``OCRAM2_AMP`` (marked ``NOLOAD``) and ``MU1_MUA``/``MU1_MUB`` hardware doorbells.
* **TI Sitara LP-AM243**: Supports ``1/up`` (``am243x-r5f-nano``) and ``2/smp`` (``am243x-r5f-full``) on R5FSS0. Core 1 split-mode release is handled externally by SBL/TISCI; both cores share ``_start`` and select their BTCM stack via ``MPIDR`` affinity bit 0. AMP channels are instantiated for R5FSS1 and the companion M4F subsystem.
* **ESP32-P4**: Supports ``1/up`` (``esp32p4-nano``) and ``2/smp`` (``esp32p4-full``). Includes the portable zero-heap ``EspHostedC6`` 12-byte framing bridge (``if_type`` STA=0, AP=1, SERIAL=2, HCI=3, 16-bit additive checksum) exposing ``rtos::net::Mac`` and ``pico2w::HciTransport`` over an abstract SDIO/SPI transport.

Measured Footprints
-------------------

.. list-table:: Measured ELF footprints (bytes)
   :header-rows: 1
   :widths: 24 14 14 14 34

   * - Preset
     - ``text``
     - ``data``
     - ``bss``
     - Artifact
   * - ``mcxn947-nano``
     - 4,952
     - 0
     - 2,816
     - ``demo.elf`` / ``demo.bin``
   * - ``mcxn947-full``
     - 71,824
     - 18,624
     - 20,248
     - ``demo.elf`` / ``demo.bin``
   * - ``imxrt1180-cm33-full``
     - 15,440
     - 12,296
     - 7,168
     - ``demo.elf`` / ``demo.bin``
   * - ``imxrt1180-cm7-full``
     - 8,204
     - 864
     - 4,912
     - ``demo.elf`` / ``demo.bin``
   * - ``am243x-r5f-nano``
     - 4,092
     - 0
     - 3,328
     - ``demo.elf`` / ``demo.hex`` (12 KiB)
   * - ``am243x-r5f-full``
     - 102,192
     - 18,624
     - 20,344
     - ``demo.elf`` / ``demo.hex`` (332 KiB)
   * - ``esp32p4-nano``
     - 4,496
     - 0
     - 3,328
     - ``demo.elf`` / ``demo.esp32p4.bin`` (4,576 B, chip ID ``0x0012``)
   * - ``esp32p4-full``
     - 98,464
     - 26,464
     - 24,784
     - ``demo.elf`` / ``demo.esp32p4.bin`` (125,008 B, chip ID ``0x0012``)

Local Build & Flash Commands
----------------------------

.. code-block:: powershell

   # Build any preset after building host tools
   cmake --preset mcxn947-full
   cmake --build --preset mcxn947-full

   # FRDM-MCXN947 (pyOCD / LinkServer over MCU-Link)
   pyocd flash -t mcxn947 build\mcxn947-full\demo.bin --base-address 0x0

   # i.MX RT1180 (J-Link / MCUXpresso LinkServer, CM33 boot + CM7 peer)
   # Load build\imxrt1180-cm33-full\demo.elf and build\imxrt1180-cm7-full\demo.elf

   # TI Sitara LP-AM243 (CCS / UniFlash / SBL multicore R5FSS0 image)
   # Load build\am243x-r5f-full\demo.elf onto R5FSS0_0 (and R5FSS0_1 in split mode)

   # ESP32-P4 (esptool, chip ID 0x0012)
   esptool.py --chip esp32p4 write_flash 0x10000 build\esp32p4-full\demo.esp32p4.bin

Verification Boundary
---------------------

All five targets are cross-built, zero-heap audited, and ``static_contract_check``
verified in the Linux VM, alongside the host unit test ``esp32p4_hosted``. Physical
board bring-up, clock-tree/PLL initialization, pinmux, and live Ethernet/Wi-Fi/BLE
RF testing have **not** been executed on hardware.
