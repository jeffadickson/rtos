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

All new firmware options (``RTOS_INTEGRITY_CHECK``, ``RTOS_STACK_PROTECTOR``,
``RTOS_POSIX_PTHREADS``, ``RTOS_NETXDUO_BSD``, ``RTOS_LTO``) default to ``OFF``
so existing nano/flight images incur zero ``.data`` or ``.bss`` overhead unless
explicitly opted in. ``RTOS_TIMER_64`` and ``RTOS_THREAD_NAMES`` default to
``ON`` and can be disabled for ultra-compact single-core software-scheduled
builds.

Runtime Control-Block & Pointer Integrity (``RTOS_INTEGRITY_CHECK``)
--------------------------------------------------------------------

Implementation lives in ``include/rtos_integrity.hpp``, ``src/kernel.cpp``,
``src/mutex.cpp``, ``src/sync.cpp``, ``include/rtos_pool.hpp``,
``include/rtos_queue.hpp``, ``include/rtos_timers.hpp``,
``include/rtos_workqueue.hpp``, ``include/rtos_thread_pool.hpp``,
``middleware/posix_pthreads/src/nxr_pthread.cpp``, and
``middleware/threadx_compat/src/tx_pools.c``.

Design (clean-room prior art, avoiding patent-pending PDV):

* ``rtos::integrity::g_cookie`` starts as a non-zero ``constinit`` seed
  (``0xA5C35A3Cu``) and is reseeded during ``start()`` on CPU 0 via
  ``reseed()`` (keeping it non-zero and odd), setting ``g_reseeded`` and
  invoking any pre-start one-shot ``g_reseal_hooks[]`` registrations.
* Classic SplitMix32 mixing (``avalanche32``, ``mix32``, ``mix_ptr``,
  ``finish``) produces a non-zero integrity tag so ``0u`` unambiguously marks
  unsealed storage.
* XOR pointer mangling (``mangle_fn``, ``verify_fn``, ``mangle_addr``,
  ``verify_addr``, ``cookie_ptr``) guards stored function pointers and saved
  return addresses before indirect invocation or context restore on both ILP32
  and LP64 targets.
* **Covered kernel & middleware structures**:

  * ``Thread``: ``mangled_entry``, ``mangled_saved_pc``,
    ``frame_integrity_tag``, and ``integrity_tag`` appended at the end of
    ``struct Thread`` (leaving ``ThreadInfo`` unchanged). Covers context bounds
    (with 2-byte alignment mask when ``sizeof(void*) == 2``), ``State`` enum
    validity, ``owned_mutexes``, ``waiting_mutex``, and ``held_mutexes`` links
    when ``RTOS_SYNC`` is enabled.
  * **Saved context frames & return addresses**: every ``rtos_port.hpp`` port
    exposes ``saved_frame_words()`` and ``frame_return_address(const uint32_t*)``.
    ``seal_thread_with_frame()`` tags suspended frames at creation and in
    ``rtos_trap()``; ``verify_thread_frame()`` verifies the mangled return
    address (``FaultKind::pointer_corrupt``) and saved GPR frame tag
    (``FaultKind::control_block_corrupt``) before dispatch.
  * **Keyed per-thread stack guards & compiler SSP**: when
    ``RTOS_INTEGRITY_CHECK`` is enabled, stack guard words are derived from
    ``g_cookie`` and ``&t`` via ``stack_guard_word()`` and rewritten at
    ``start()``. Optional ``RTOS_STACK_PROTECTOR`` enables
    ``-fstack-protector-strong`` on non-Z80 firmware (``rtos``, ``demo``,
    ``nexrt_posix``, ``nexrt_posix_fs``, ``nexrt_tx_compat``), defines
    ``RTOS_BUILD_FIRMWARE=1`` on ``rtos``, boot-seeds ``__stack_chk_guard``,
    and routes ``__stack_chk_fail()`` to ``stop(FaultKind::stack_guard, 0x535350u, ...)``
    (both symbols marked ``__attribute__((used))`` for LTO safety).
  * ``Cpu`` (``KernelHooks``, ``IrqSlot`` handlers, period, clock, running
    flag) and ``Registry`` (thread table pointers, count, ``BudgetFaultHook``).
  * ``Mutex``, ``Semaphore``, ``EventFlags``, and ``WaitQueue``:
    ``WaitQueue`` mangles ``on_change`` (``mangled_on_change_``), detects
    cycles/count mismatches, and enforces ``t->wait.queue == this``
    backpointers; ``Semaphore`` additionally rejects ``valid_ && count_ > maximum_``.
  * ``FixedPool`` (hashes ``in_use_[]`` and appends 8-byte keyed inter-block
    overflow canary words verified on ``release_locked()``), ``Queue``,
    ``WorkQueue`` (mangled ``handler`` + item tags verified before execution),
    and ``TimerTable`` (deferred post-reseed mangled ``callback`` + slot tags).
  * POSIX control blocks: ``ThreadNode::mangled_entry`` (resealed during
    ``start()`` via ``reseal_posix_threads`` and checked in
    ``thread_trampoline``, ``join``, and ``detach``), ``nxr_pthread_mutex_t``,
    ``nxr_pthread_cond_t``, ``nxr_sem_t``, ``nxr_pthread_fastqueue_t``,
    ``nxr_pthread_eventflags_t``, and ``nxr_pthread_mempool_t``.
  * ThreadX pools: ``TX_BLOCK_POOL``, ``TX_BYTE_POOL``, and ``TX_BYTE_HDR``
    carry SplitMix32 tags and bounds/alignment checks in
    ``middleware/threadx_compat/src/tx_pools.c``, returning ``TX_POOL_ERROR``
    on corruption.
* **Fault reporting**: ``rtos::FaultKind::control_block_corrupt`` (``7``) and
  ``rtos::FaultKind::pointer_corrupt`` (``8``), emitting
  ``rtos::trace::ev_integrity_fault`` (``0x000Fu``). Inside ``stop()``,
  corrupted ``event``, ``fatal_report``, and ``fatal`` hook pointers are
  skipped before calling.

Note that ``emit()`` and ``check_budget_watchdog()`` verify their hook pointers
whenever non-null; ``verify_cpu()`` and ``verify_registry()`` verify all stored
mangled hook pointers unconditionally.

Configurability & Dead-Stripping Options
----------------------------------------

* **``RTOS_TIMER_64`` (default ``ON``)**: setting ``OFF`` switches
  ``rtos::TimeCycles``, ``Cpu::{deadline, boot_time, last_account}``,
  ``elapsed_ticks()``, and all 13 ``rtos_port.hpp`` ports to wrap-safe 32-bit
  timer math (enforced single-core software scheduling via ``static_assert``),
  eliminating 64-bit division helpers (``__udivmoddi4``) and 64-bit software
  timer state.
* **``RTOS_THREAD_NAMES`` (default ``ON``)**: setting ``OFF`` removes
  ``Thread::name`` from TCB storage and guards all reads/writes.
* **``RTOS_STACK_PROTECTOR`` (default ``OFF``)**: enables
  ``-fstack-protector-strong`` on non-Z80 firmware builds with boot-seeded
  ``__stack_chk_guard`` and ``__stack_chk_fail`` routing to
  ``FaultKind::stack_guard``.
* **``RTOS_LTO`` (default ``OFF``)**: enables ``-flto=auto -ffat-lto-objects``
  (link ``-flto=auto``) on GNU or ``-flto`` on Clang across non-Z80 firmware
  targets. Freestanding memory builtins in ``src/memory.cpp`` live in a
  separate non-LTO ``rtos_mem`` archive linked publicly by ``rtos`` so GNU
  ``ld`` resolves post-LTO synthesized ``memset``/``memcpy`` calls cleanly.

The existing documented ``rm57l-nano`` preset is preserved intact; the new
``rm57l-nano32`` preset showcases ``examples/nano.cpp`` with
``RTOS_MAX_THREADS=1``, ``RTOS_IDLE_STACK_BYTES=512``,
``RTOS_BOOT_STACK_BYTES=2048``, ``RTOS_TIMER_64=OFF``,
``RTOS_THREAD_NAMES=OFF``, and ``RTOS_LTO=ON`` (all optional modules ``OFF``).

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

.. list-table:: Measured GCC 13.3.0 kernel coverage (71/71 host CTest passed)
   :header-rows: 1
   :widths: 22 24 24 15 15

   * - Source File
     - Lines
     - Branches
     - Gate (Line / Branch)
     - Status
   * - ``src/kernel.cpp``
     - 638/702 (90.88%)
     - 413/628 (65.76%)
     - 88% / 64%
     - PASS
   * - ``src/sync.cpp``
     - 238/247 (96.36%)
     - 164/202 (81.19%)
     - 88% / 64%
     - PASS
   * - ``src/mutex.cpp``
     - 133/135 (98.52%)
     - 93/111 (83.78%)
     - 88% / 64%
     - PASS

Showcase Presets & Measured Footprints
--------------------------------------

``examples/posix_integrity_suite.cpp`` exercises ``RTOS_INTEGRITY_CHECK``,
``RTOS_STACK_PROTECTOR``, ``nexrt::posix``, ``nexrt::posix_fs``, and
``nexrt::netxduo_bsd`` together on ``LAUNCHXL2-RM57L`` via ``rm57l-posix``.
``rm57l-nano32`` exercises ``examples/nano.cpp`` with ``RTOS_TIMER_64=OFF``,
``RTOS_THREAD_NAMES=OFF``, and ``RTOS_LTO=ON``:

.. list-table:: Measured ELF footprints (bytes, ``MinSizeRel``, zero-heap audited)
   :header-rows: 1
   :widths: 24 12 12 12 40

   * - Preset
     - ``text``
     - ``data``
     - ``bss``
     - Notes
   * - ``rm57l-posix``
     - 94,396
     - 14,228
     - 77,504
     - ARMv7-R Cortex-R5F, ``RTOS_STACK_PROTECTOR=ON`` (``__stack_chk_guard``/``__stack_chk_fail`` linked), ``static_contract_check`` 9/9 PASS
   * - ``rm57l-nano32``
     - 2,620
     - 0
     - 1,168
     - ``RTOS_TIMER_64=OFF``, ``RTOS_THREAD_NAMES=OFF``, ``RTOS_LTO=ON``; ``static_contract_check`` 9/9 PASS; no ``__udivmoddi4``/``last_lo``/``::hi$``/``snapshot``/``set_priority``/``set_preemption_threshold``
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
     - 72,384
     - 18,624
     - 20,448
     - Regression (new options ``OFF``), audit PASS
   * - ``esp32p4-full``
     - 99,040
     - 26,464
     - 24,992
     - Regression (new options ``OFF``), ESP32 image 125,584 bytes

Local Build & Coverage Commands
-------------------------------

.. code-block:: powershell

   # Build and verify host coverage gate (requires GCC + gcov)
   cmake --preset host-coverage
   cmake --build --preset host-coverage -j
   ctest --test-dir build/host-coverage --output-on-failure
   cmake --build --preset host-coverage --target coverage_check

   # Cross-compile RM57L integrity + SSP + POSIX + FileX FS + BSD sockets showcase
   cmake --preset rm57l-posix
   cmake --build --preset rm57l-posix --target demo
   cmake --build --preset rm57l-posix --target static_contract_check

   # Cross-compile ultra-compact 32-bit timer + LTO showcase
   cmake --preset rm57l-nano32
   cmake --build --preset rm57l-nano32 --target demo
   cmake --build --preset rm57l-nano32 --target static_contract_check

Verification Boundary
---------------------

All verification was performed on a Linux x86-64 VM using Clang 18.1.3
(``build/host``, 71/71 passed in 2.84s), GCC 13.3.0 with ``gcov``
(``build/host-coverage``, 71/71 passed in 2.55s), and ARM/RISC-V cross-compilers
with zero-heap ELF audits (plus 9/9 ``static_contract_check`` on both
``rm57l-posix`` and ``rm57l-nano32``).

``sphinx-build`` and ``llvm-cov``/``llvm-profdata`` are not installed in this
VM, and physical execution on ``LAUNCHXL2-RM57L``, live Ethernet/BSD socket
traffic, and physical storage media were **not** tested.
