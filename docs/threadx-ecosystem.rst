Eclipse ThreadX Ecosystem & Thread Viewer Integration
======================================================

Overview
--------

NexRT integrates three key capabilities inspired by and directly compatible
with the MIT-licensed **Eclipse ThreadX** ecosystem—preserving static boot-time
storage and passing the zero-heap ELF audit (``Rtos.Tools audit``) and
``static_contract_check`` across every configuration:

1. **Kernel Preemption-Threshold™** inside the native NexRT scheduler.
2. **Thread Viewer compatibility**: a zero-heap target TraceX ``.trx`` binary
   ring, host C# converter/validator/interactive HTML Thread Viewer in
   ``Rtos.Tools``, and OpenOCD / J-Link / GDB ThreadX thread-viewer globals.
3. **Vendored MIT Eclipse ThreadX libraries** (``NetX Duo`` + ``NetX Crypto`` +
   ``TSN``, ``FileX``, and ``USBX`` device stack) layered over a zero-heap
   ``azrtos::threadx`` compatibility shim.

All firmware ThreadX options (``RTOS_THREADX_COMPAT``, ``RTOS_NX_CRYPTO``,
``RTOS_FILEX``, ``RTOS_USBX``, ``RTOS_NETXDUO``) default to ``OFF`` so existing
nano/flight images remain unaffected unless opted in. Host builds compile all
five libraries unconditionally so CTest covers the complete stack.

Kernel Preemption-Threshold™
----------------------------

NexRT supports non-preemptive ceiling thresholds matching ThreadX semantics
(note that NexRT uses *higher numeric value = higher priority*):

* ``rtos::set_preemption_threshold(Thread&, uint8_t threshold, uint8_t* old_threshold = nullptr)``
* ``rtos::set_preemption_threshold(uint8_t threshold, uint8_t* old_threshold = nullptr)``
* ``rtos::preemption_threshold(const Thread&)``
* ``rtos::PreemptionThresholdGuard`` (RAII scoped ceiling raise/restore)
* ``rtos::ThreadInfo::preemption_threshold`` (appended to preserve aggregate
  compatibility)
* ``rtos::trace::ev_preempt_threshold`` (``0x000Eu``) trace event emitted on
  threshold updates

Semantics verified by host test ``preemption_threshold``:

* Default threshold equals base priority; thresholds below base priority are
  rejected.
* Raising a thread's threshold above its base priority disables equal-priority
  round-robin time slicing and blocks preemption by ready threads with
  ``priority <= threshold``.
* Threads with ``priority > threshold`` still preempt immediately without
  rotating the equal-priority ring.
* Explicit ``rtos::yield()`` ignores the threshold and yields voluntarily.
* ``set_priority()`` tracks the threshold downward when still at default, and
  preserves an explicitly raised ceiling unless base priority exceeds it.

Thread Viewer Support
---------------------

TraceX ``.trx`` Target Recorder (``include/rtos_tracex.hpp``)
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

``rtos::trace::TraceXBuffer<MaxObjects, MaxEvents>`` writes standard TraceX
binary ring images directly into static RAM (48-byte control header with magic
``0x54585442``, 48-byte object registry entries, 32-byte event records, and
``0xAAAAAAAA`` / ``0xBBBBBBBB`` / ``0xCCCCCCCC`` sentinels). It supports direct
kernel event capture via ``on_kernel_event()`` and offline import from NexRT
``TraceRing`` (``NXTR``) dumps via ``import_ring()``.

Host C# Converter, Validator & HTML Thread Viewer (``tools/Rtos.Tools/TraceXTool.cs``)
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

``Rtos.Tools`` provides two commands for inspecting traces without requiring a
Windows GUI debugger:

* ``tracex-convert --in <ring.nxtr> --out <trace.trx> [--threads <spec>]`` —
  converts a NexRT ``NXTR`` v1 binary ring dump into a little-endian ``.trx``
  image.
* ``tracex-inspect --in <trace.trx> [--html <viewer.html>]`` — validates
  little-endian or big-endian ``.trx`` structure, prints an ASCII thread
  timeline, and optionally generates a self-contained interactive HTML canvas
  Thread Viewer.

OpenOCD / J-Link / GDB ThreadX Viewer ABI
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

``middleware/threadx_compat/src/tx_pools.c`` exports the standard ThreadX
thread-awareness symbols with matching leading ``TX_THREAD`` fields:

* ``_tx_thread_current_ptr``
* ``_tx_thread_created_ptr``
* ``_tx_thread_created_count``
* ``_tx_thread_system_state``
* ``_tx_build_options``
* ``_tx_version_id``
* ``_tx_trace_buffer_current_ptr``

On firmware, ``rtos::tx_compat::sync_thread_viewer()`` (in
``middleware/threadx_compat/src/tx_nexrt_firmware.cpp``) mirrors native NexRT
``ThreadInfo`` snapshots into static shadow ``TX_THREAD`` nodes so OpenOCD,
SEGGER J-Link, and GDB ThreadX plugins display native NexRT threads alongside
any ``TX_THREAD`` instances.

On host builds, ``_tx_thread_current_ptr`` maps to thread-local storage so
concurrent POSIX pthreads used by NetX Duo tests never clobber one another.

Vendored MIT Upstream Libraries
-------------------------------

Exact upstream commits vendored unmodified (runtime C/H sources and
``LICENSE.txt`` only) are recorded in
``third_party/eclipse-threadx/UPSTREAM.md``:

.. list-table:: Vendored Eclipse ThreadX components (MIT License)
   :header-rows: 1
   :widths: 18 42 40

   * - Component
     - Pinned Commit SHA
     - Vendored Subdirectories
   * - FileX
     - ``6f6caab57ea531fa7ebdc28e0e98f461e12e1056``
     - ``common/inc``, ``common/src``
   * - USBX
     - ``d947676a22b9e0aa569bab818e592b1b75a685d3``
     - ``common/core``, ``common/usbx_device_classes``
   * - NetX Duo
     - ``c690f59f9a5195c465153e90ef56b865337a8a62``
     - ``common``, ``crypto_libraries``, ``nx_secure``, ``tsn``, ``addons/{BSD,dhcp,dns,mqtt,ptp,sntp}``

Zero-Heap Integration Layer
---------------------------

* **CMake targets** (``cmake/threadx-libraries.cmake``):
  ``azrtos::threadx`` (``nexrt_tx_compat``), ``nexrt::nx_crypto``,
  ``nexrt::filex``, ``nexrt::usbx``, and ``nexrt::netxduo`` (with shared
  zero-heap xorshift32 PRNG ``nexrt_tx_rand``).
* **Port headers**: ``middleware/threadx_compat/ports/{nx_crypto,filex,usbx,netxduo}/``
  disable dynamic allocation, avoid ``stdlib.h`` / ``rand()``, and preserve
  64-bit pointer safety on LP64 hosts via ``tx_thread_nx_extension`` and
  ``tx_timer_nx_extension``.
* **C++20 bridges**:
  ``include/rtos_nx_crypto.hpp`` (SHA-256, HMAC-SHA256, AES-256-GCM),
  ``include/rtos_filex.hpp`` (caller-owned RAM disk + Fault-Tolerant FAT),
  ``include/rtos_usbx.hpp`` (standalone USBX device stack / CDC-ACM), and
  ``include/rtos_netxduo.hpp`` (IPv4/IPv6 + TSN bridge over
  ``rtos::net::Ethernet``).
* **Excluded host-only simulation sources**: ``ux_dcd_sim_slave_*.c`` and
  ``ux_utility_pci_{read,write}.c`` are filtered out of ``nexrt_usbx``.

Showcase Presets & Measured Footprints
--------------------------------------

``examples/threadx_suite.cpp`` enables all five libraries together with
Preemption-Threshold™, TraceX recording, and ``sync_thread_viewer()``:

.. list-table:: Measured ELF footprints (bytes, ``MinSizeRel``, zero-heap audited)
   :header-rows: 1
   :widths: 28 14 14 14 30

   * - Preset
     - ``text``
     - ``data``
     - ``bss``
     - Notes
   * - ``rm57l-threadx``
     - 57,120
     - 12,336
     - 64,464
     - ARMv7-R lockstep Cortex-R5F (``-marm``), ``static_contract_check`` 9/9 PASS
   * - ``imxrt1180-cm7-threadx``
     - 38,724
     - 12,336
     - 64,432
     - ARMv7-M Cortex-M7 (``-mthumb``)

Regression checks after enabling Preemption-Threshold™ (ThreadX options ``OFF``):

* ``rm57l-flight``: ``text=11,888``, ``data=56``, ``bss=9,256`` (zero-heap audit PASS)
* ``mcxn947-full``: ``text=72,300``, ``data=18,624``, ``bss=20,448`` (zero-heap audit PASS)
* ``esp32p4-full``: ``text=99,056``, ``data=26,464``, ``bss=24,992`` (zero-heap audit PASS; ESP32 image 125,600 bytes)

Local Build & Trace Viewer Commands
-----------------------------------

.. code-block:: powershell

   # Build showcase firmware (RM57L or i.MX RT1180 CM7)
   cmake --preset rm57l-threadx
   cmake --build --preset rm57l-threadx --target demo

   cmake --preset imxrt1180-cm7-threadx
   cmake --build --preset imxrt1180-cm7-threadx --target demo

   # Convert an NXTR dump and open the self-contained HTML Thread Viewer
   .\build\host\native-tools\Rtos.Tools\Rtos.Tools.exe tracex-convert --in ring.nxtr --out trace.trx
   .\build\host\native-tools\Rtos.Tools\Rtos.Tools.exe tracex-inspect --in trace.trx --html viewer.html
   Start-Process viewer.html

Verification Boundary
---------------------

All 66 configured host CTest cases (including ``preemption_threshold``,
``tracex_viewer``, ``tracex_tool_roundtrip``, ``tx_nx_crypto``, ``tx_filex``,
``tx_usbx``, and ``tx_netxduo``) pass on Linux x86-64, and both showcase
firmware presets cross-compile with zero heap/allocator symbols and no dynamic
C++ constructors (plus 9/9 ``static_contract_check`` on ``rm57l-threadx``).

Physical execution on ``LAUNCHXL2-RM57L``, ``i.MX RT1180``, real USB device
controllers, live Ethernet/TSN PHYs, OpenOCD/J-Link live attach, and the
Windows desktop TraceX GUI application were **not** tested in this Linux VM;
``.trx`` layout compatibility is validated against upstream headers and the C#
``TraceXTool`` parser/self-test.
