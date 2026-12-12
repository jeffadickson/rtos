Protection and reusable jobs
============================

Run the integration example
---------------------------

From the checkout root use an existing writable directory in ``$out``.
Provide Clang and LLD 19, QEMU system ARM and RISC-V, riscv64-unknown-elf-gcc
with RV32IM multilib and arm-none-eabi-gcc with Cortex-M3 soft-float multilib.
Alternatively pass ``-DARM_LIBGCC=/path/to/libgcc.a`` on the first configure.

.. code-block:: bash

   test -d "$out" && test -d ports/protection || exit 1
   cmake -S . -B "$out/guards" -G Ninja -DRTOS_TARGET_ID=qemu-protection
   test -d "$out/guards" || exit 1
   cmake --build "$out/guards" -j2
   ctest --test-dir "$out/guards" -j2 --repeat until-fail:50 --output-on-failure
   cmake -S . -B "$out/dualpool" -G Ninja -DRTOS_TARGET_ID=qemu-virt-dual \
     -DRTOS_CPU_COUNT=2 -DRTOS_THREAD_POOL=ON -DRTOS_NOTIFY_SLOTS=4
   test -d "$out/dualpool" || exit 1
   cmake --build "$out/dualpool" -j4
   ctest --test-dir "$out/dualpool" -j4 --repeat until-fail:25 --output-on-failure

The first build runs ``examples/protection.cpp`` on RV32 virt and MPS2
AN385. The second exercises job reuse on the dual-CPU ports. Both are
simulation configurations. The ordinary firmware build keeps the new
features off by default. Use matching definitions for C++, assembly and
all modules since options alter the Thread layout.

Hardware boundaries
-------------------

* ``RTOS_HW_PROTECT=ON`` requires stack sentinels and 32-byte aligned
  stack bases. RV32 owns a standard 16-entry PMP bank from reset. It
  verifies address and configuration readback and locks one read-only
  NAPOT entry per registered stack including idle. Capacity is 15 application
  slots, or 11 with user mode. Pool slots count even when free. Exceeding
  capacity stops boot. A lock remains until hardware reset. Guards catch
  stores within the lowest 32 bytes. They cannot catch a jump over them.
  The known sentinel pattern is readable even by U-mode. Privileged tasks
  remain trusted. Paging, Smepmp, nested traps and shared firmware ownership
  of PMP are outside this profile. Confirm CSR support on the actual device.
* ``RTOS_USER_MODE=ON`` requires hardware protection and software
  scheduling. See :doc:`portable` for the dual-CPU configuration. RV32 checks misa.U and changes unlocked entries
  12 and 13 for user dispatch. Traps swap to a trusted stack before any
  memory save. Each protected Thread reserves another 144 bytes for saved
  state. Cortex-M3 requires at least three MPU regions, uses unprivileged
  Thread mode on PSP and validates space for software stacking on MSP.
  Its guard follows the running thread. User memory violations handled by
  MemManage or synchronous RV32 faults quarantine the task. Unsupported
  ARM faults may halt the system. No guarantee covers availability, DMA,
  debugger access, semihosting, side channels or privileged diagnostics.
* Register a ``UserStack<1024>`` and ``RTOS_USER_TEXT void task(uint32_t)``
  with ``create_user`` before start. Allowed sizes are powers of two from
  512 through 32768 bytes, aligned to size. All user code shares one
  linker-reserved 4096-byte RX page. Only the current stack payload is RW
  and non-executable. Avoid helpers, globals, literal data and runtime calls
  outside the page. Inspect the final disassembly. User code can call
  ``user::yield``, ``ticks``, ``sleep_for`` and ``exit`` within that namespace.
  Only scalar arguments cross SVC or ECALL. Unknown operations return
  UINT32_MAX. Sleep delays above 0x7fffffff ticks fail. Returning exits.
  The API does not isolate arbitrary ELF modules or provide IPC syscalls.

The design retains the NexRT registry and exception ABI. The
`RISC-V privileged specification <https://docs.riscv.org/reference/isa/v20240411/_attachments/riscv-privileged.pdf>`_
describes PMP locking. The
`CMSIS Cortex-M MPU interface <https://arm-software.github.io/CMSIS_5/Core/html/group__mpu__functions.html>`_
offers region helpers but still requires port-specific context switching.
`Zephyr user mode <https://docs.zephyrproject.org/latest/kernel/usermode/overview.html>`_
provides a broader kernel and object model. Adopting it would replace the
requested kernel integration. No code or dependency was imported.

Pool lifecycle and optional services
------------------------------------

Enable ``RTOS_THREAD_POOL`` with ``RTOS_SYNC`` on non-flight software
schedulers. Reserve ``ThreadPool<Count,Bytes>`` on the boot CPU. This takes
permanent registry slots and storage. From a trusted thread call
``spawn(handle,entry,arg,priority)``. Keep arguments and names alive.
``reclaim(handle)`` returns busy until the terminal job has switched away
on every CPU. ``restart(handle,entry,arg,priority)`` replaces a terminal
incarnation directly and updates the handle. A one-slot pool provides in-place restart. Use ``restart(thread)`` to rerun a permanent trusted thread with its
existing entry, argument, priority, affinity and budget. It preserves
logical identity across runs. User tasks are excluded from both restart APIs. Stop external DMA and callbacks before reuse. Reinitialization
clears stack payload and thread state under the scheduler lock, with
latency proportional to stack size. Use WorkQueue for short jobs.

Compare handles using pool, index and generation. Reclaim invalidates
a handle immediately. A generation at UINT32_MAX retires the slot after
reclaim. Use pool ``status``, ``set_priority`` and ``notify``. Only notify
supports ISR delivery among mutators. Raw thread mutators reject pool
members. Compare snapshot pointers with their generations. No forced
termination, automatic device recovery or hardware scheduler reset is offered.

* ``RTOS_NOTIFY_SLOTS`` accepts 1 through 4. Existing calls select zero.
  Use ``notify_at``, ``notify_at_from_isr`` and ``wait_notification_at``
  for other indices. Only a matching slot wakes the waiter.
* ``StreamBuffer<Capacity,Trigger>`` wakes pending reads when at least
  Trigger bytes are buffered. NoWait reads can consume partial data.
* ``initialize_subsystems`` validates an explicit, strictly increasing
  table of InitStep values before invoking any callback. A failed callback
  returns its index and leaves earlier effects in place.

Verification record
-------------------

The following results describe commit 7e742fe before the additional services.
Draft requirements reside in ``requirements/protection.sdoc``.
On Ubuntu 24.04 WSL with Clang/LLVM 19.1.1, QEMU 8.2.2, CMake 3.28.3
and Ninja 1.11.1, the two protection tests passed 50 times each and
the four pool-enabled AMP/SMP tests passed 25 times each. Zero failures
or skips. The protection example checks malformed registration, scalar
calls, user returns, denied kernel reads and writes, denied peer-stack
writes and 32 job incarnations. RV32 finishes by checking the cause,
address and sentinel after a deliberate privileged guard store. Both
also passed once with watermarking disabled. The static ELF audit passed
on both protected images, six pool-enabled dual images, flight and ARM
stress. No target line or branch instrumentation, physical hardware,
adversarial qualification, timing bound or formal proof is claimed.

Use the host build in :doc:`multicore`. All 52 host tests passed.
The lifecycle fixture includes 10,000 malformed and valid handle trials
with mt19937 seed 726314. No failing counterexample occurred. Per-fixture
LLVM line / branch coverage was 100% / 76.39% for rtos_thread_pool.hpp,
100% / 91.67% for rtos_init.hpp and 46.25% / 34.80% for kernel.cpp in
lifecycle. In rtos_gaps, rtos_stream.hpp reached 98.62% / 60.00%.
All five lifecycle mutations were killed with zero build or anchor errors.
Run mutations only in a disposable checkout with its own managed host build.

.. code-block:: bash

   test -d "$out/host" && test -d requirements || exit 1
   for f in lifecycle rtos_gaps; do
     LLVM_PROFILE_FILE="$out/$f.profraw" "$out/host/${f}_test" || exit 1
     llvm-profdata-19 merge -sparse "$out/$f.profraw" -o "$out/$f.prof"
     llvm-cov-19 report "$out/host/${f}_test" -instr-profile="$out/$f.prof" \
       -ignore-filename-regex='(/tests/|/usr/)'
   done
   uv tool run strictdoc export --no-parallelization --formats html \
     --output-dir "$out/sdoc2" requirements/nexrt.sdoc requirements/multicore.sdoc requirements/protection.sdoc
   test -d "$snapshot" && test -d "$out/lmut" || exit 1
   cmake --build "$out/lmut" -j5 --target mutate_tool lifecycle_test rtos_gaps_test
   dotnet "$out/lmut/managed-tools/NexRT.Mutate/NexRT.Mutate.dll" run "$snapshot" "$out/lmut" --suite lifecycle

Tested source SHA-256 values for LF files on base 9213751

.. code-block:: text

    73587a2064ab51969995dc406a10546e764e97d5f9d34d63e12d25f5f22d6a0f  src/kernel.cpp
    955917849a7490be1e68a07a013b57919035031a9a43fef9186a8a590a91fd13  ports/riscue/pmp.hpp
    d4faf38d4eaf518389883ab753a04883b2f6a0737e89de10cc2cccf96dc2daff  include/rtos_thread_pool.hpp
    89e365114c798fb59d46122133e9eef8f77032661e0b9b965abdf68a92e411a0  examples/protection.cpp
