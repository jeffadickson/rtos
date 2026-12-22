TI Hercules LAUNCHXL2-RM57L (Lockstep Cortex-R5F)
===================================================

Overview
--------

The ``hercules-rm57l`` port targets the **TI Hercules RM57L843** on the
``LAUNCHXL2-RM57L`` LaunchPad—a little-endian dual-core **lockstep**
ARM Cortex-R5F running behind the CCM-R5F comparator (one logical CPU to NexRT,
zero SMP lock overhead). Standard ``arm-none-eabi-gcc`` builds all three presets
(``rm57l-nano``, ``rm57l-flight``, ``rm57l-full``) without heap allocation or
runtime C++ constructors.

Memory Map and Safety Hardware
------------------------------

* **Flash**: ``0x00000000`` (4 MiB ECC Flash; ARMv7-R vector table at ``0x00000000``)
* **SRAM**: ``0x08000000`` (508 KiB ECC L2RAM + boot/exception stack at top)
* **Retained SRAM**: ``0x0807F000`` (4 KiB ``.retained`` section for ``BootHandoff`` and ``CrashRecord``)
* **Lockstep Startup** (``start.S``): Zeroes all core and banked mode registers (FIQ/IRQ/ABT/UND/SVC/SYS) before touching memory, and triggers hardware L2RAM ECC auto-init (``MINITGCR`` / ``MSINENA``) **only on cold power-on reset** so ``.retained`` survives warm ``DWWD`` watchdog and software resets.
* **CP15 PMSAv7 MPU Stack Guard**: When ``RTOS_HW_PROTECT=ON``, ``configure_protection()`` programs MPU Region 15 as a 32-byte read-only XN guard at the bottom of the running thread's stack with ``SCTLR.BR | SCTLR.M`` enabled.
* **RTI + Windowed DWWD Watchdog**: Counter Block 0 runs at 1 MHz (``RTICLK`` 75 MHz / 75) for monotonic timing and tickless compare scheduling via ``VIM`` channel 2. The hardware Digital Windowed Watchdog (``DWWD``, 50% window) is wired directly to the hardened ``rtos::watchdog::Supervisor`` (``set_pet_window()``, per-task ``min_interval``/``max_interval``, thread binding, trace emission, bounded auto-restart, and ``HealthManager`` escalation).
* **Console & Peripherals**: ``SCI1`` (``0xFFF7E400``, routed to XDS110 USB-Serial, 115200 8N1), ``ESM`` error status (``0xFFFFF500``), and ``EMAC``/``MDIO``/``CPPI RAM`` address windows.

Measured Footprints
-------------------

.. list-table:: Measured ELF footprints (bytes)
   :header-rows: 1
   :widths: 22 14 14 14 36

   * - Preset
     - ``text``
     - ``data``
     - ``bss``
     - Highlights
   * - ``rm57l-nano``
     - 4,848
     - 0
     - 3,344
     - Minimal lockstep UP baseline (``SCI1`` + ``RTI``)
   * - ``rm57l-flight``
     - 11,748
     - 56
     - 9,256
     - ``RTOS_FLIGHT_BUILD``, MPU guard, tickless, ``DWWD``, budget + starvation watcher
   * - ``rm57l-full``
     - 101,884
     - 13,064
     - 23,328
     - Full diagnostic stack, ``ThreadPool`` budgets, auto-restart ``Supervisor``, ``NetStack``

Local Build & Flash Commands
----------------------------

.. code-block:: powershell

   cmake --preset rm57l-flight
   cmake --build --preset rm57l-flight

   # Flash via TI UniFlash / DSLite over onboard XDS110
   dslite --config=RM57L843.ccxml -e -f -v build\rm57l-flight\demo.elf

Verification Boundary
---------------------

All three presets are cross-built, zero-heap audited, and ``static_contract_check``
verified (9/9 checks) in the Linux VM; the hardened thread watcher invariants are
exercised by host unit test ``thread_watcher``. Physical ``LAUNCHXL2-RM57L``
bring-up, PLL/clock-tree init, pinmux, lockstep CCM fault injection, live DWWD
reset timing, and EMAC traffic have **not** been tested on hardware.
