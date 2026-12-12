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
  See :doc:`portable` for native CLIC entry and board routing requirements.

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

Storage and Ethernet workers
----------------------------

NXR-SERVICE-006 through NXR-SERVICE-008 are draft. Include
``rtos_io_services.hpp``. Enable RTOS_STORAGE and RTOS_ETHERNET for
the combined CMake target ``nexrt::io_services``. Individual services
can use their own module targets. Applications allocate instances,
stacks and workers explicitly. No default task or scheduler change
is required. Keep all service objects and driver contexts alive.

**Ownership.** At boot assign one trusted client ID per producer and
one permanent worker per device. Configure grants before publishing
the instance. File masks cover IDs 0 through 31 subject to the journal's
own capacity. Grant frame transmission separately. Never accept a client
ID directly from user code. A trusted worker owns initialization,
maintenance, statistics and every device callback. A separate task
must use submit and collect, even for reads. Each ID has one outstanding
request per service, including any unread reply. Round-robin selection
prevents repeated submissions by one client monopolizing the worker.

.. code-block:: cpp

   using Journal = rtos::storage::JournalFs<12,8,128>;
   using Files = rtos::io::FileService<Journal,5,64>;
   constinit Files files;
   constinit rtos::io::NetworkService<5,64> network;
   // See examples/io_stress.cpp for boot, worker and producer entry points.

**Backpressure.** A successful submit copies the request. Busy leaves
the existing transaction intact. Collect until ready with a caller
deadline, then inspect the actual device result. A collection timeout
does not cancel an operation. Quiesce the client before restart(id).
Pending submissions or replies are discarded, and already executing
work can still commit. Reconcile the device state before retrying.
The owner does not retry a failed write or uncertain transmission.
TX success means the MAC accepted a copy. A subsequent link failure may
still lose it. Delivery guarantees require application acknowledgements.

**Timing.** Slot copies and the bounded scan use the kernel gate on
firmware. Account for configured payload size in interrupt budgets.
All device calls run outside that gate. Service one request per step,
and poll Ethernet up to the supplied RX budget even with TX pending.
Schedule maintenance on the file owner between batches. It attempts
one remount after an I/O or corruption error, or one GC step when the
free reserve is low. JournalFs may also reclaim synchronously on write.
Neither an erase nor a full remount has a measured worst-case deadline.
Choose budgets and worker priorities for the actual driver. Callbacks
must return within a driver-defined bound. Recovery cannot preempt a
callback that never returns.

**Protection.** RTOS_USER_IO defaults off. With RTOS_USER_MODE, enable
it and supply the trusted user_io_request policy shown in the example.
It runs in trap context. Only perform short nonblocking slot operations.
The example maps one specific thread to file 3 for byte reads and writes
and denies file 0. The low byte selects the file and the next byte holds
write data. Submission returns zero, collection returns 1 while pending,
256 plus the byte on success or UINT32_MAX on rejection. Raw frames and
arbitrary buffers remain privileged. No user pointer is dereferenced.

**AMP.** The gateway in rtos_io_amp.hpp uses a two-entry AmpLink per
direction, with one request outstanding per remote client. Bind it to
dedicated local slots. Match wire layout, widths and byte order on both
images. A peer restart abandons the transaction. Run the gateway often
enough to meet the peer deadline. Waiting, empty, changed and full are
transient. Stop on invalid, corrupt or exhausted. Never mount the same
flash independently from both images. Owner restart, lost power on both
CPUs and noncoherent shared memory require board integration.

**DMA.** The optional rtos_io_dma.hpp stages frames in whole aligned
cache lines. Copy into TX staging, clean, then publish. Prepare RX
storage before posting and invalidate after matching completion before
copying to the caller. Callbacks must handle bus mappings, fences,
cache maintenance and device ownership. Forward completion tokens to
the owner. A failed publish must leave no active transfer. For a driver
error, repeated TX busy or persistent loss of link, the owner attempts
stop before reinitialization. A failed stop keeps the device offline.
Call quiesced only after all DMA has stopped. A stopped engine can
discard frames. The model checks lifecycle and callback order only.

Reproduction and simulation evidence
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

On base cb87f03, WSL Ubuntu 24.04, Clang/LLVM 19.1.1, CTest 3.28.3,
QEMU 8.2.2. Use the tools and PATH from :doc:`multicore`. From the
repository root run the following in a fresh Linux output directory.

.. code-block:: bash

   test -d ports/multicore && test -d examples || exit 1
   out=$(mktemp -d) || exit 1
   test -d "$out" || exit 1
   for protected in OFF ON; do
     build="$out/io-$protected"
     cmake -S . -B "$build" -G Ninja -DRTOS_TARGET_ID=qemu-virt-dual \
       -DRTOS_CPU_COUNT=2 -DRTOS_IO_STRESS=ON -DRTOS_THREAD_POOL=ON \
       -DRTOS_NOTIFY_SLOTS=4 -DRTOS_USER_MODE="$protected" || exit 1
     test -d "$build" || exit 1
     cmake --build "$build" -j4 || exit 1
     ctest --test-dir "$build" -j4 --repeat until-fail:25 --output-on-failure || exit 1
   done

All 200 final C++20 runs passed. Four cases per profile (AArch64 and
RV32, SMP and AMP), 25 repetitions per case. All 12 ELF audits passed.
The workload uses actual scheduling, JournalFs, SerialNorAdapter,
Ethernet, ThreadPool and the AMP transport. The SPI flash, MAC, DMA
and cache operations are simulated. Each boot first cuts power mid-program
and verifies the old byte after remount. Two local producers then run
160 rounds each with distinct priorities. Every eighth round deletes
and checks absence. Each AMP run adds 160 remote write/read/transmit
rounds. All told, the checks required 80000 successful file write/read
pairs, 8000 deletes and 80000 accepted frames. RX constantly supplies
frames including short ones. Each run checks two MAC recoveries and
recycles a task that exited with a request outstanding. Fifty privileged
AMP runs rebooted the remote image with an unread reply. Protected runs
checked actual user traps instead. No physical device was accessed.

Use the instrumented host build and ELF audit commands in :doc:`multicore`.
The 56-test host suite passed. The io_services fixture includes 12000
seeded operations (MT19937 0x494f5343), malformed lengths and operations,
remounts, three concurrent senders with 5000 frames each, stale DMA
completions, failed stop and abandoned AMP work. Four isolated mutations
triggered assertions when removing the file permission check, busy slot
check, stale completion check or mandatory stop. The initial mutation
setup shared temporary headers and was discarded. The final run used a
fresh directory with the gateway and mutated service header together.
ASan and UBSan passed for the host service fixture.

.. code-block:: bash

   test -d "$out/host" && test -d tests || exit 1
   LLVM_PROFILE_FILE="$out/io.profraw" "$out/host/io_services_test"
   llvm-profdata-19 merge -sparse "$out/io.profraw" -o "$out/io.prof"
   llvm-cov-19 report "$out/host/io_services_test" -instr-profile="$out/io.prof"
   clang++-19 -std=c++20 -O1 -Wall -Wextra -Werror -Iinclude -pthread \
     -fsanitize=address,undefined tests/io_services.cpp src/storage.cpp src/ethernet.cpp -o "$out/io-san"
   "$out/io-san"

LLVM coverage in that fixture was 145/145 lines and 95/116 branches
for rtos_io_services.hpp, 45/45 and 44/60 for rtos_io_dma.hpp, 52/67
and 29/52 for rtos_io_amp.hpp. No target line or branch measurements
were collected. These finite tests do not establish a latency bound.

The stock privileged and protected dual profiles and the unprotected
service profile with ThreadPool disabled each passed all four cases
once after the stress run. The off profile omits client recycling.

Protocol reuse trial
~~~~~~~~~~~~~~~~~~~~

Retain NexRT JournalFs and Ethernet from cb87f03. JournalFs already
owns the on-media format and wear policy. Replacing it would require
media migration. The Ethernet driver contract is already bounded and
copy-based. The new slots add the missing per-client reply lifecycle.
AmpLink handles transport generation checks.

For IPv4, the external
`lwIP 2.2.1 source <https://github.com/lwip-tcpip/lwip/tree/77dcd25a72509eb83f72b033d219b1d40cd8eb95>`_
supports a raw API on the same worker. Use NO_SYS and periodic
sys_check_timeouts. The separate hosted trial uses a 24 KiB internal
arena plus static pools, with no socket thread. Preserve upstream
`license notices <https://github.com/lwip-tcpip/lwip/blob/77dcd25a72509eb83f72b033d219b1d40cd8eb95/COPYING>`_
when redistributing. No upstream source is vendored. Supply LWIP_DIR
pointing to a local checkout of STABLE-2_2_1_RELEASE.

.. code-block:: bash

   test -d "$out" && test -d tests/lwip && test -d "$LWIP_DIR/src" || exit 1
   git -C "$LWIP_DIR" rev-parse HEAD
   cmake -S tests/lwip -B "$out/lw" -G Ninja -DLWIP_DIR="$LWIP_DIR" \
     -DCMAKE_C_COMPILER=clang-19 -DCMAKE_CXX_COMPILER=clang++-19 \
     -DCMAKE_CXX_FLAGS="-fprofile-instr-generate -fcoverage-mapping" || exit 1
   test -d "$out/lw" || exit 1
   cmake --build "$out/lw" -j4 || exit 1
   LLVM_PROFILE_FILE="$out/lw.profraw" ctest --test-dir "$out/lw" --output-on-failure

The trial passed 1/1 with seed 42. A synthetic peer requested ARP.
The actual protocol stack emitted the reply, a checked UDP payload,
a TCP SYN and a DHCP Discover through the service. The test used an
isolated host adapter. TCP session establishment, lease acquisition,
firmware footprint and real network throughput remain unmeasured.
The trial code reached 99/101 lines and 60/100 branches. The external
C stack was not instrumented. Keep this dependency optional.

Tested LF SHA-256 values

.. code-block:: text

   c51dceabcdebd85067add73c8205cb4ab0da73fb43e00d8d096f1d4407b6e374  include/rtos_io_amp.hpp
   baca83a03b238d9e84b89d9e669e3dbda79f06e3305791f2bbd586ad8f857740  include/rtos_io_dma.hpp
   a41e7a8b7ce58feac73de0268f834628d1ffe2dbc26213c1a8f024361fc7a3fc  include/rtos_io_services.hpp
   1f1d4576eb34b45ef0717f8160aa7523795dda516fe26b9436c96fac044764e7  examples/io_stress.cpp
   b7ee24791fd8a8eaa6da1b5632594dbf6727d607b7757aa0725fa17447ffea1f  tests/io_services.cpp
   7bf9689bc97a0302adb84bb9af1c1e861d01c779b5b6add121bbc602062d234e  tests/lwip/trial.cpp
