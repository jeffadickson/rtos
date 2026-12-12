Optional scheduling and IPC services
====================================

Choose the operation by ownership
---------------------------------

Enable ``RTOS_SYNC`` and ``RTOS_POLL`` to use ``rtos_poll.hpp``.
Configure one permanent ``PollSet<N>`` before sharing it. Add a Semaphore,
Queue or EventFlags with an any-bit mask. Wait returns a zero-based
source index. The initial scan and enrollment share the scheduler lock.
The wait uses a single existing thread node so deadlines, cancellation
and owner cleanup follow the ordinary wait path. The returned observation
does not reserve a token or message. Consume with NoWait and retry within
the original deadline if another task got there first.

.. code-block:: cpp

   rtos::PollSet<2> ready;
   rtos::Semaphore pending(0, 1);
   rtos::EventFlags events;
   // During setup, check each returned Result.
   auto first = ready.add(pending);
   auto second = ready.add(events, 0x04);
   // In a thread, wait at most 20 ticks.
   size_t index{};
   auto result = ready.wait(index, 20);

Readiness publication scans blocked observers and their sources while
serialized. Budget for up to RTOS_MAX_THREADS times N comparisons and
ordinary list unlink costs. This includes publication in an ISR.
The design follows the non-consuming model in
`Zephyr polling <https://docs.zephyrproject.org/latest/kernel/services/polling.html>`_
using the existing NexRT wait and cancellation implementation.

``PoolQueue<Frame,N>`` in ``rtos_pool_queue.hpp`` transfers ownership of
typed slabs in FIFO order. Acquire a Lease, fill the full payload via
``data(lease)``, then send it. Receive a fresh lease, use the same
payload address and release it. Release can also abandon an unsent
reservation. All operations are nonblocking and support thread and ISR use.
Each slot reserves its own place in the index ring. The fixed free list
and ring replace the separate allocating and copying wait paths of
FixedPool and Queue. No payload copy occurs in the critical section.
Pointer use must end before successful transfer or release. This contract
does not revoke a cached pointer or clean DMA caches. Each ownership
change checks identity and generation. Slots retire before generation
wrap. Contents persist until the next writer replaces them.

Scheduling and interrupts
-------------------------

* ``Mutex(MutexPolicy::ceiling, 6)`` raises the owner's effective priority
  immediately. A higher base priority at acquisition is invalid. The default
  mutex uses inheritance. Both use the same donation and owner-exit logic.
  CeilingResource remains a compatibility wrapper. This does not establish
  a system-wide blocking bound or suppress round-robin peers.
* ``PreemptLock`` needs synchronization and a software scheduler. Check
  ``acquired()`` before relying on it. Up to 255 nested scopes defer
  switches for the calling task. Timer and peripheral IRQs continue.
  Sleeps with positive delays and calls that would park reject blocking.
  Exit and quarantine still take precedence. The outer destructor requests
  rescheduling. Keep scopes short. Other CPUs can still access shared data.
* With ``RTOS_TRACE`` the existing event hook also receives ``ev_idle``
  before the port idle instruction. Callback code must be bounded and
  nonblocking. For permanent-thread restart see :doc:`protection`.
* Before start register an IRQ number, handler, context and priority.
  MPS2 assigns subpriorities 0 through 3 within one scheduler group.
  Lower numbers win pending arbitration. BASEPRI 0x40 remains distinct
  from SVC. The port owns priority grouping. See
  `CMSIS NVIC <https://arm-software.github.io/CMSIS_6/latest/Core/group__NVIC__gr.html>`_.
* Single-hart RV32 defaults to one direct input. For routed delivery set
  ``RTOS_IRQ_LINES`` to the largest supported source ID plus one, up to
  1024. Register a permanent controller before its sources. ID zero is
  reserved for a withdrawn interrupt. See ``examples/protection.cpp``
  for QEMU virt source 10 using the
  `PLIC 1.0 interface <https://docs.riscv.org/reference/plic/index.html>`_.
  The Clic adapter requires board arbitration and acknowledgment callbacks
  for non-vectored sources presented as machine external interrupts.
  Native CLIC vector entry and board-specific interrupt routing remain open.

Evidence
--------

On the same toolchain as :doc:`protection`, all 53 host tests passed.
Each of the two protection profiles passed 50 times with the updated
example, including a timer while locked and restart of a permanent job.
The RV32 example now also checks UART interrupt delivery and PollSet.
Each dual-CPU profile passed 25 times with default settings and 25 with
the pool enabled. ARM stress passed with 2000 messages and 2000 token
handoffs. The initial priority grouping masked SVC at BASEPRI 0x40.
The corrected configuration passed that regression. CLIC was exercised
only against modeled registers. No physical-board measurements were made.

Use the host commands in :doc:`multicore` and run the per-test coverage
loop in :doc:`protection` for ``services`` and ``lifecycle``. In services,
LLVM line / branch coverage was 100% / 87.50% for rtos_poll.hpp,
100% / 80.95% for rtos_pool_queue.hpp and 100% / 56.67% for rtos_irq.hpp.
In lifecycle, kernel.cpp reached 53.16% / 38.55%. No target coverage
instrumentation was used. The services fixture compares 10000 queue
operations to a reference deque with mt19937 seed 19123. The services2
mutation suite initially missed SLAB_OWNER. Two live leases in distinct
pools with identical slot and generation reproduced the gap. With that
case retained, services2 killed 4/4 and lifecycle killed 5/5. Use the
disposable build instructions in :doc:`protection` with services_test
also built and repeat the mutation command with ``--suite services2``.

Tested SHA-256 values for LF files on base 7e742fe

.. code-block:: text

   eef061e81816ac82a1c296e66b7e5fef6c47885894961dfbb332cd8a04991b0b  src/kernel.cpp
   67981c68081b6ee17a346e17103bade3365ba84268b333b9227141ce7c0c21af  include/rtos_pool_queue.hpp
   81fdfde89c85942b3fe7cb202fca60c214c69f9fb9a9b9138a10f5ffdcc57734  tests/services.cpp
