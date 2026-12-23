Runtime Integrity, Zero-Heap POSIX & Coverage Gate
==================================================

Overview
--------

NexRT adds three clean-room, zero-heap capabilities inspired by modern embedded
safety/POSIX RTOS workflows (such as the concepts advertised for PX5 RTOS,
implemented strictly from scratch without proprietary code or patent-pending
schemes):

1. **Runtime control-block & pointer integrity checks**
   (``RTOS_INTEGRITY_CHECK``) using classic keyed SplitMix32 mixing and XOR
   pointer mangling with a boot-seeded odd cookie.
2. **Zero-heap POSIX ``pthreads`` + ``Pthreads+`` static extensions**, a
   fixed-slot POSIX file wrapper over Eclipse FileX (``nexrt::posix_fs``), and
   NetX Duo BSD 4.3 sockets (``nexrt::netxduo_bsd``).
3. **Kernel line & branch coverage gate** implemented in Native AOT C#
   (``tools/Rtos.Tools/CoverageTool.cs``) and wired to the ``host-coverage``
   CMake preset and ``coverage_check`` target.

All new firmware options (``RTOS_INTEGRITY_CHECK``, ``RTOS_POSIX_PTHREADS``,
``RTOS_NETXDUO_BSD``) default to ``OFF`` so existing nano/flight images incur
zero ``.data`` or ``.bss`` overhead unless explicitly opted in.

Runtime Control-Block & Pointer Integrity (``RTOS_INTEGRITY_CHECK``)
--------------------------------------------------------------------

Implementation lives in ``include/rtos_integrity.hpp``, ``src/kernel.cpp``,
``src/mutex.cpp``, ``src/sync.cpp``, ``include/rtos_pool.hpp``,
``include/rtos_queue.hpp``, and ``include/rtos_thread_pool.hpp``.

Design (clean-room prior art, avoiding patent-pending PDV):

* ``rtos::integrity::g_cookie`` starts as a non-zero ``constinit`` seed
  (``0xA5C35A3Cu``) and is reseeded during ``start()`` on CPU 0 via
  ``reseed()`` (keeping it non-zero and odd).
* Classic SplitMix32 mixing (``avalanche32``, ``mix32``, ``mix_ptr``,
  ``finish``) produces a non-zero integrity tag so ``0u`` unambiguously marks
  unsealed storage.
* XOR pointer mangling (``mangle_fn``, ``verify_fn``, ``cookie_ptr``) guards
  every stored function pointer before indirect invocation on both ILP32 and
  LP64 targets.
* **Covered structures**: ``Thread`` (``mangled_entry`` and ``integrity_tag``
  appended at the end so ``ThreadInfo`` stays unchanged; context pointer bounds
  and ``State`` enum validity checked), ``Cpu`` (``KernelHooks``, ``IrqSlot``
  handlers, period, clock, running flag), ``Registry`` (thread table pointers,
  count, ``BudgetFaultHook``), ``Mutex`` (also checking
  ``waiters_.on_change == &Mutex::changed`` and ``waiters_.observer == this``),
  ``WaitQueue`` (link/count consistency and cycle detection), ``FixedPool``,
  and ``Queue``.
* **Fault reporting**: ``rtos::FaultKind::control_block_corrupt`` (``7``) and
  ``rtos::FaultKind::pointer_corrupt`` (``8``), emitting
  ``rtos::trace::ev_integrity_fault`` (``0x000Fu``). Inside ``stop()``,
  corrupted ``event``, ``fatal_report``, and ``fatal`` hook pointers are
  skipped before calling.

Note that ``emit()`` and ``check_budget_watchdog()`` verify their hook pointers
whenever non-null; ``verify_cpu()`` and ``verify_registry()`` verify all stored
mangled hook pointers unconditionally.

Zero-Heap POSIX ``pthreads``, FileX FS & NetX Duo BSD Sockets
-------------------------------------------------------------

All POSIX layers reserve bounded ``constinit`` static pools with zero heap
allocation and zero dynamic C++ constructors:

* **``RTOS_POSIX_PTHREADS`` (``nexrt::posix``, requires ``RTOS_SYNC``)**:
  * Public C/C++ API in ``middleware/posix_pthreads/inc/nxr_pthread.h``
    (``nxr_pthread_*``, ``nxr_sem_*``, ``nxr_sched_yield``,
    ``nxr_clock_{gettime,getres}``, ``nxr_nanosleep``, ``nxr_usleep``).
  * Supports joinable/detached threads, recursive and error-checking mutexes,
    priority inheritance and priority protect protocols, condition variables,
    counting semaphores, and static ``Pthreads+`` extensions:
    ``nxr_pthread_attr_setcontroladdr``, ``nxr_pthread_attr_setname``,
    ``nxr_pthread_attr_setpreemptionthreshold``, ``nxr_pthread_fastqueue_*``,
    ``nxr_pthread_eventflags_*``, and ``nxr_pthread_mempool_*`` (integrity-
    checked caller-owned block pool up to 32 blocks with double-free
    rejection).
  * Firmware-only standard-name wrappers live under
    ``middleware/posix_pthreads/inc/posix/{pthread.h,semaphore.h,sched.h,fcntl.h,unistd.h}``
    and are never added to host include paths so host glibc headers are never
    shadowed.
* **POSIX File Wrapper over FileX (``nexrt::posix_fs``)**:
  * ``middleware/posix_pthreads/inc/nxr_posix_fs.h`` provides a fixed 8-slot
    (``NXR_POSIX_MAX_FDS``) static ``FX_FILE`` descriptor table exposing
    ``nxr_posix_fs_mount``, ``nxr_posix_fs_unmount``, ``nxr_open``,
    ``nxr_close``, ``nxr_read``, ``nxr_write``, ``nxr_lseek``, ``nxr_unlink``,
    ``nxr_mkdir``, ``nxr_stat``, and ``nxr_fsync``.
* **NetX Duo BSD 4.3 Sockets (``RTOS_NETXDUO_BSD``, ``nexrt::netxduo_bsd``)**:
  * Builds upstream ``addons/BSD/nxd_bsd.c`` with
    ``NX_BSD_TIMEOUT_PROCESS_IN_TIMER`` and ``NX_BSD_ENABLE_NATIVE_API``.
  * ``middleware/threadx_compat/inc/tx_api.h`` supplies ``bsd_errno``,
    ``TX_TIMER::tx_timer_internal``, and ``TX_EVENT_FLAGS_GROUP`` suspension
    fields, and matches upstream's non-``volatile`` ``_tx_thread_current_ptr``
    declaration (``nx_port.h`` continues to load it atomically).

Kernel Line & Branch Coverage Gate
----------------------------------

``tools/Rtos.Tools/CoverageTool.cs`` implements ``Rtos.Tools coverage`` in C#
with XML documentation comments (no custom Python tooling). It invokes
``gcov -b -j -t`` (and also supports ``llvm-cov`` JSON export), merges counts
across multiple ``.gcda`` files, skips compiler-synthesized exception-unwind
branches (``throw: true``, since firmware builds with ``-fno-exceptions``), and
enforces per-file line and branch minimums.

The ``host-coverage`` preset in ``CMakePresets.json`` configures GCC
(``gcc``/``g++``) with ``RTOS_HOST_COVERAGE=ON`` (``--coverage -O0 -g``) and
exposes the ``coverage_check`` target in ``cmake/host-tests.cmake`` with
calibrated defaults ``RTOS_COVERAGE_MIN_LINE=88`` and
``RTOS_COVERAGE_MIN_BRANCH=64``.

.. list-table:: Measured GCC 13.3.0 kernel coverage (70/70 host CTest passed)
   :header-rows: 1
   :widths: 22 24 24 15 15

   * - Source File
     - Lines
     - Branches
     - Gate (Line / Branch)
     - Status
   * - ``src/kernel.cpp``
     - 601/663 (90.65%)
     - 398/606 (65.68%)
     - 88% / 64%
     - PASS
   * - ``src/sync.cpp``
     - 175/176 (99.43%)
     - 144/171 (84.21%)
     - 88% / 64%
     - PASS
   * - ``src/mutex.cpp``
     - 131/131 (100.00%)
     - 91/106 (85.85%)
     - 88% / 64%
     - PASS

Showcase Preset & Measured Footprints
-------------------------------------

``examples/posix_integrity_suite.cpp`` exercises ``RTOS_INTEGRITY_CHECK``,
``nexrt::posix``, ``nexrt::posix_fs``, and ``nexrt::netxduo_bsd`` together on
``LAUNCHXL2-RM57L`` via the ``rm57l-posix`` preset:

.. list-table:: Measured ELF footprints (bytes, ``MinSizeRel``, zero-heap audited)
   :header-rows: 1
   :widths: 24 12 12 12 40

   * - Preset
     - ``text``
     - ``data``
     - ``bss``
     - Notes
   * - ``rm57l-posix``
     - 90,288
     - 13,416
     - 76,960
     - ARMv7-R Cortex-R5F, ``static_contract_check`` 9/9 PASS
   * - ``rm57l-flight``
     - 11,916
     - 56
     - 9,256
     - Regression (new options ``OFF``), audit PASS
   * - ``rm57l-threadx``
     - 57,172
     - 12,336
     - 64,496
     - Regression (new options ``OFF``), audit PASS
   * - ``mcxn947-full``
     - 72,352
     - 18,624
     - 20,448
     - Regression (new options ``OFF``), audit PASS
   * - ``esp32p4-full``
     - 99,120
     - 26,464
     - 24,992
     - Regression (new options ``OFF``), ESP32 image 125,664 bytes

Local Build & Coverage Commands
-------------------------------

.. code-block:: powershell

   # Build and verify host coverage gate (requires GCC + gcov)
   cmake --preset host-coverage
   cmake --build --preset host-coverage -j
   ctest --test-dir build/host-coverage --output-on-failure
   cmake --build --preset host-coverage --target coverage_check

   # Cross-compile RM57L integrity + POSIX + FileX FS + BSD sockets showcase
   cmake --preset rm57l-posix
   cmake --build --preset rm57l-posix --target demo
   cmake --build --preset rm57l-posix --target static_contract_check

Verification Boundary
---------------------

All verification was performed on a Linux x86-64 VM using Clang 18.1.3
(``build/host``), GCC 13.3.0 with ``gcov`` (``build/host-coverage``), and
ARM/RISC-V cross-compilers with zero-heap ELF audits (plus 9/9
``static_contract_check`` on ``rm57l-posix``).

``sphinx-build`` and ``llvm-cov``/``llvm-profdata`` are not installed in this
VM, and physical execution on ``LAUNCHXL2-RM57L``, live Ethernet/BSD socket
traffic, and physical storage media were **not** tested.
