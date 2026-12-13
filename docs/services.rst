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

I/O deadline investigation
~~~~~~~~~~~~~~~~~~~~~~~~~~

NXR-SERVICE-009 is a draft diagnostic requirement. The ten-minute
campaign on 29b7243 completed 1920 tests with two RV32 SMP failures,
one per profile. The UART output indicated line 59 (interleaved in the protected case),
where one check combined
the 7000-tick deadline with sleep_for(1). All 24 original binary hashes
verified. Both original RV32 SMP images passed when QEMU had two host
CPUs and hit the combined check when pinned to one. That experiment
cannot distinguish which condition failed on the historical runs.

The original diagnostic firmware split those checks, printed the caller, tick,
worker sweep counts and client progress, and elected a single UART
reporter per image. Counters are relaxed atomic samples, so they need
not describe the same instant. The original AMP peers reported only
local counters. See issue 5 below for the shared reporter. A count of 160 means that
client completed its loop. The time check is sampled at worker pauses,
so the printed tick may exceed the limit. The 1 kHz tick, 7000-tick
guard and CTest timeout were unchanged. The source was 29b7243 plus
the diagnostic change to examples/io_stress.cpp, SHA-256
075b6f882b044e44f20ce2105db5f9a2a1296bfc95fd3205a5c30b7737054184.
The separate MT3 profile was added after these images were built.

For a negative test, replace only the one-tick sleep in pause_tick
with sleep_for(0x80000000u) in an isolated build. Both privileged
SMP images failed as expected, reporting sleep-rejected instead of
deadline. The current host io_services fixture repeated the header
coverage counts above. The target-only diagnostics have no line or
branch coverage measurement.

**Reproduction.** Use the tool versions and ON/OFF build commands above.
Use a separate build directory per profile. For the 69-minute run,
start one loop per profile concurrently with a common 4140-second
monotonic admission window. Each loop runs the following once per
batch, records its return code and elapsed time, and continues after
test failures. Drain the last batches after the window. Do not run
the affinity controls as part of these counts.

.. code-block:: bash

   test -d "$build" || exit 1
   ctest --test-dir "$build" -j2 --output-on-failure


.. note::

   In the historical results below, default means spin-only and assisted
   means the earlier interrupt-assisted implementation. The recommendations
   describe those builds. See :doc:`multicore` for the current SMP default
   and the procedure for upgrading existing caches.

**69-minute result, 2026-12-12.** The window ran from 19:27:46 UTC
through 20:36:46 UTC. The final batch drained by 20:36:48.43 UTC.
The two unpinned loops completed 1714 privileged and 1634 protected
batches. Each test rebooted the guest. This was a repeated-boot test,
with no claim that one kernel ran uninterrupted for 69 minutes.

======================  =========  ==========  ======
Configuration           Passed     Deadlines   Total
======================  =========  ==========  ======
Privileged AArch64 AMP  1714       0           1714
Privileged RV32 AMP     1714       0           1714
Privileged AArch64 SMP  1704       10          1714
Privileged RV32 SMP     1702       12          1714
Protected AArch64 AMP   1634       0           1634
Protected RV32 AMP      1634       0           1634
Protected AArch64 SMP   1629       5           1634
Protected RV32 SMP      1622       12          1634
Total                   13353      39          13392
======================  =========  ==========  ======

All 39 failures were deadline reports between ticks 7000 and 7139.
The storage worker reported first in 23 cases and the network worker
in 16. Neither identifies the task responsible for the delay.
There were no sleep rejections, host timeouts or failed data checks
in the logs. A missed deadline leaves the rest of that workload
unverified. The SMP timing requirement remains open.

The host exposed 12 logical CPUs. For each batch estimate WSL-wide
CPU pressure by dividing the change in /proc/pressure/cpu some total
(microseconds) by elapsed microseconds between consecutive batch
starts, including the final stop sample. At least one runnable task
was waiting during that fraction of the interval. These descriptive
groups were selected after observation. Batch windows overlap across
profiles. The samples include other host work, including concurrent
low-priority RTL builds, synthesis and the separate control runs.
The first failures preceded those RTL jobs.

=====================  ========  ==============
CPU pressure           Batches   Failed batches
=====================  ========  ==============
Below 5%               2743      0
5% to below 20%        339       1
At least 20%           266       29
=====================  ========  ==============

All 24 original ELF and binary hashes verified after the campaign.
Rebuilding after the separate MT3 integration at 11696a0 with the
same diagnostics produced 12 byte-identical flat binaries. All eight
integration cases and 12 static ELF audits passed on that rebuild.

**Controls.** To replay on a host with CPUs 0 and 1 available, run
both profiles from the corresponding build directories. Test
multi-thread TCG with mask 0,1 before and after each one-CPU
comparison. On mask 0 test both multi and single threading. To measure
instruction-count timing separately, add the indicated icount option
only for single-thread TCG.

.. code-block:: bash

   test -d "$build/ports/multicore" || exit 1
   cd "$build/ports/multicore" || exit 1
   mask=0
   mode=multi
   extra=()
   # For the separate timing sweep, use mode=single and shifts 3, 4, 5.
   # extra=(-icount shift=4,align=off,sleep=off)
   opts=(-accel "tcg,thread=$mode" "${extra[@]}" -smp 2 -nic none -display none -monitor none -serial stdio)
   timeout 14 taskset -c "$mask" qemu-system-riscv32 -M virt -bios none -kernel rv-smp.elf "${opts[@]}"
   timeout 14 taskset -c "$mask" qemu-system-aarch64 -M virt,gic-version=2 -cpu cortex-a53 \
     -semihosting -kernel arm-smp.bin "${opts[@]}"

All eight multi-threaded controls with two available host CPUs passed.
All eight one-CPU controls exceeded the deadline. In the separate
instruction-count sweep, table entries are passes out of five on a
single host CPU with two virtual CPUs. All 15 misses were deadlines.

=======================  =======  =======  =======
Profile                  Shift 3  Shift 4  Shift 5
=======================  =======  =======  =======
AArch64 privileged       5        5        5
AArch64 protected        5        0        5
RV32 privileged          5        5        0
RV32 protected           5        5        0
=======================  =======  =======  =======

The protected ARM case passed at shifts 3 and 5 but failed at 4.
Instruction scheduling and interrupt phase matter. These are synthetic
timing controls, with no conversion to a qualified CPU frequency.

**Where execution went.** For privileged RV32 SMP, repeat the two
single-thread timing controls with shifts 4 and 5, replacing the host
timeout with 720 seconds for logging. Add QEMU flags
``-d exec,nochain``. Stream stderr into the following aggregation,
keeping guest serial stdout separate. Logging may affect timing.
Translation block occurrences are counts of block entries, with no
weighting by instructions, duration or useful work.

.. code-block:: bash

   mawk -F/ '/^Trace [0-9]+:/ {count[$2]++;n++} END {for(k in count) print count[k],k;print n,"total"}' | sort -rn
   test -f rv-smp.elf || exit 1
   llvm-addr2line-19 -aifC -e rv-smp.elf 0x80003064 0x80003948 0x80001f34 0x800029d4
   llvm-objdump-19 -dC --no-show-raw-insn --start-address=0x80003040 --stop-address=0x80003084 rv-smp.elf

In this binary PC 0x80003064 loads the FIFO gate's serving counter,
executes an acquire fence and branches back until this hart owns its
ticket. That block alone accounted for 46320088 of 49945533 entries
(92.74%) in the successful shift-4 control and 70095694 of 72963150
(96.07%) in the failed shift-5 control. The initial shift-5 trace hit
a 240-second logging timeout and was excluded. The complete replay
matched all five untraced misses at tick 7030 with 37 and 44 local
rounds finished. The other leading wait sites map to critical_enter,
sleep_for and ticks.

A vCPU can burn guest time while its peer cannot release the gate.
Both controls show heavy spinning, so its presence alone cannot
classify a failure. The data support contention as a contributor.
They do not establish the cause of every unpinned miss, a general
deadlock or a latency guarantee. Preserve the deadline and distinguish
functional data checks from timing failures. Before changing production
locking, compare gate wait and hold times on a reserved two-vCPU host
against the same binaries on a busy host.

Default SMP gate under contention, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

NXR-SERVICE-009 and NXR-SIM-SMP-003 remain draft. At 7fb948d, the
default FIFO lock can form a convoy. A CPU that has released the gate
can immediately request another ticket. If the next owner is off the
host CPU, the releasing CPU can spend its next execution window waiting
behind it. Guest time continues to advance. The combined service test
still checks 160 rounds per client against 7000 ticks and retains the
ten-second process timeout.

**Controlled comparison.** Use the dual I/O images from the replay
in :doc:`multicore` with both gate settings. Run the two multi-threaded
QEMU commands from the controls above concurrently, one per architecture,
with user mode on. Alternate which affinity case runs first over four
rounds. RV32 uses CPUs 4,5 in odd rounds and 6,7 in even rounds. ARM
uses the same pair in the shared case and the opposite pair in the
disjoint case. CPU affinity does not reserve capacity for the guests.
Run default, assisted and diagnostic pairs in that order per case.

=======================  ===========  =============  ==============
Affinity                 Default      Assisted       Diagnostic
=======================  ===========  =============  ==============
Shared pair              0/8          8/8            0/8
Disjoint pairs           6/8          8/8            6/8
=======================  ===========  =============  ==============

With no affinity restriction, launch both architectures and both user
profiles together (four SMP guests, default QEMU acceleration). Run
six batches per build, alternating assisted/default/diagnostic with the
reverse order. The default passed 20/24. All four misses occurred in
batch six with both clients making prior progress. The assisted build
passed 24/24 and the diagnostic build passed 18/24. Batches overlapped
other work on a 12-logical-CPU WSL host. These clustered observations
are not independent failure-rate samples.

**Diagnostic scope.** A disposable copy of the default source sampled
the existing timer before reserving an outer ticket, after acquiring
it, and just before advancing the serving word. Per CPU, accumulate
acquisition minus request as wait and release sample minus acquisition
as hold. When the prior release sample falls inside a wait, also sum
the interval from that sample to acquisition. This last interval is
part of wait. It includes unlock instructions, scheduling delays and
observation overhead. It cannot establish exactly when the lock was
free. Terminal UART samples of the peer can be in flight. Treat them
as approximate telemetry. Timer reads themselves perturb the workload.

Divide summed CPU times by the sum of the two first-request to
last-acquisition intervals within each boot. Average those ratios
equally across boots so ARM and RV32 timer units never mix. This
measures elapsed guest time, including descheduling, not CPU utilization.

============================  =======  ====================  =======
Diagnostic boots              Wait     From release sample   Hold
============================  =======  ====================  =======
Shared pair, 8 misses         94.66%   46.04%                3.20%
Disjoint pairs, 6 passes      39.61%   14.78%                16.67%
Disjoint pairs, 2 misses      86.34%   40.54%                5.72%
Unpinned, 18 passes           24.08%   7.82%                 16.33%
Unpinned, 6 misses            82.62%   38.97%                6.23%
============================  =======  ====================  =======

A separate sequential diagnostic control repeated both architectures
and both user settings three times. All 12 passed on CPUs 0,1 and all
12 missed on CPU 0 alone. Some workload phases overlapped other runs.
The per-boot measurements support expensive ticket handoff as a major
contributor. They cannot assign a cause to every historical miss.

**Changing the competing guests.** Restrict four concurrent two-vCPU
guests to the same four host CPUs with ``timeout 10 taskset -c 4-7``
before each QEMU command. Use two copies of each architecture. Enable
user mode in odd rounds only. A preliminary mixed group (one copy per
architecture per gate) passed 24/24 over six rounds. In a fresh run,
compare all-default, mixed and all-assisted groups, rotating the first
group each round in that order for six rounds. Wait for all four
processes before starting the next group. The mixed group launches
the assisted pair first. QEMU 8.2.2 used its default acceleration.

========================  ======  ==================  =====================
Group and measured gate   Passes  Mean wall seconds   Mean process CPU (s)
========================  ======  ==================  =====================
All default               0/24    7.361               7.176
Mixed, default            12/12   2.933               2.892
Mixed, assisted           12/12   2.339               1.439
All assisted              24/24   2.296               1.453
========================  ======  ==================  =====================

GNU time measured the timeout command and child, including failed
runs. Process CPU is user plus system seconds. These are different
completion outcomes, so the table cannot establish a speedup. Of the
24 default-only boots, 23 printed a deadline and NexRT FAIL. One
protected ARM guest printed only the start of its deadline report
before the external timeout. Its exact tick and progress are unknown.

Changing the other pair's gate was enough for unchanged default
guests to finish in this comparison. Do not use mixed batches alone
to qualify the default path. Keep separate homogeneous workloads and
record available CPU capacity. Keep the assisted gate opt-in pending
a longer homogeneous comparison with normal and oversubscribed loads.
This experiment covers simulated two-CPU systems only.

Extended SMP comparison and timer latency, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

For NXR-SIM-SMP-003 and NXR-SERVICE-009 the test unit here is one
complete two-vCPU SMP guest. Every batch started four guests, one
each for ARM and RV32 with user mode on and off. Use the I/O replay
builds in :doc:`multicore` at ea3d77e (firmware unchanged from
7fb948d). Use QEMU 8.2.2 with default acceleration, a ten-second
external timeout, no network device and the original 7000-tick
deadline. Run the same gate in all four guests. Do not mix gate
settings within a batch. Wait for all four exits before starting the
next batch. Other work ran on this 12-logical-CPU WSL host.

The four cases are default unpinned (A), assisted unpinned (B),
assisted restricted to CPUs 4 through 7 (C) and default restricted
to the same CPUs (D). Each restricted batch uses eight vCPUs on
four logical CPUs via ``timeout 10 taskset -c 4-7``. Unpinned runs
use ``timeout 10`` directly. Repeat the four round orders ABCD, BDAC,
DCBA and CADB four times. Each case contributes 64 boots. Results
within a batch are correlated.

**Unmodified images, 22:28:27 to 22:34:53 UTC.** All eight input
hashes verified. Successful boots required NexRT PASS and zero exit.
Wall time in seconds includes process startup and shutdown. Median and
95th percentile are nearest ranks among passes only. Dashes denote an
insufficient sample for a distribution.

=====================  ======  =========  =========  ======  ======  ======
Gate and affinity      Passes  Deadlines  Timeouts   Median  P95     Max
=====================  ======  =========  =========  ======  ======  ======
A default unpinned     61/64   3          1          1.88    6.14    7.32
B assisted unpinned    64/64   0          0          2.46    4.21    4.93
C assisted restricted  64/64   0          0          2.29    3.34    3.53
D default restricted   1/64    63         27         --      --      7.07
=====================  ======  =========  =========  ======  ======  ======

Timeouts are a subset of deadline misses. All 66 failures printed a
guest tick at or above 7000, even when output was later interrupted.
The three unpinned misses used protected images (two RV32, one ARM).
A guest can finish its work inside the tick limit even when host wall
time exceeds seven seconds. Serial output went directly to the external
artifact drive. The extra logging cost can affect shutdown timing.

**Timer measurement.** A disposable diagnostic copy used Clang
19.1.1, the same profiles and SMP-only builds. With interrupts
masked it sampled the guest timer immediately before and after each
outer gate acquisition once a local period was configured. For timer
traps it also sampled at the start of the C++ handler before acquiring
the gate and at the existing timer accounting read. The first interval
from the programmed deadline includes any host delay, IRQ masking and
assembly entry. The second interval includes gate acquisition, probe
accounting and handler work before the read. Their sum is lateness at
accounting. The first interval can itself include a preceding critical
section. Neither interval isolates the physical cost of interrupt entry.

Use the local 1 ms period (10000 RV32 or 62500 ARM counter units)
to normalize each CPU record. For each interval record count, sum,
maximum and counts at or above 1, 10 and 50 periods. Check monotone
threshold counts, matching trap counts, exact addition of interval
sums, maximum bounds and nondecreasing clocks. In an initial diagnostic
run 18 of 128 CPU rows failed consistency checks because UART printing
could interleave with updates. Discard the entire initial timing sample.
The revised probe acquires the gate once after the terminal outcome,
copies both rows and unlocks before printing. The extra acquisition
is included in gate metrics. Serial output and timer
reads change scheduling. Probe firmware is excluded from the main
comparison. Eight serial calibration boots (one per profile,
architecture and gate, single-thread TCG, icount shift 3 on CPU 10)
passed with 16 consistent CPU records. The loaded probe repeated
the four round orders once, with serial logs buffered on Linux storage.

All 128 loaded CPU rows passed consistency checks on the synchronized
rerun. A, B and C each passed 16/16. D missed 16/16. For each case
the gate column shows the longest measured acquisition. The next
three columns show maximum timer delays in milliseconds. Maxima may
come from different events. The final column counts timer traps with
at least 10 ms total delay, over all sampled timer traps. A delayed
trap can cover several missed periods.

======  =======  ========  ========  ========  =============
Case    Gate     Before    Inside    Total     At least 10ms
======  =======  ========  ========  ========  =============
A       115.844  115.501   110.104   116.178   1875/17737
B       53.136   52.870    53.253    53.371    1130/25583
C       46.490   61.849    37.025    63.037    1415/24622
D       117.119  117.120   85.246    134.157   8454/12072
======  =======  ========  ========  ========  =============

In C, 150 traps spent at least 10 ms between C++ entry and timer
accounting and 1099 were already at least 10 ms late on entry. The
largest total delay and the largest pre-entry delay both occurred
in round three on protected ARM. The counter snapshots cannot pair
individual events. Trace IRQ masking and host vCPU scheduling around
long pre-entry delays before assigning cause. The assisted gate
improved completion under overcommit but had a higher unpinned
median. Keep it opt-in. No upper bound, hardware qualification or
repeat of the original 69-minute campaign is implied.

Interrupt masking and the first protected tick, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

At daf5ce5, follow NXR-SIM-SMP-003 and NXR-SERVICE-009 with a
disposable Clang 19.1.1 probe. In src/kernel.cpp, acquire runs after
masking interrupts or entering a trap. Track each CPU's outermost
acquisition through the matching release, including a synchronous
reschedule inside a critical section. A blocked task's lifetime is
not a CPU mask duration. Save request, grant, pre-release and
post-release times on that CPU. In the next timer trap sample the
clock before acquire, then read the saved interval while holding the
gate. Copy both result rows under the gate before UART output.

**Loaded test.** Repeat the four batch orders above once with these
SMP-only images. Use Linux-local logs and the original timeout and
deadline. All 128 CPU rows satisfied timestamp ordering, category
counts and interval sum checks. Count timer entries at least ten
local periods (10 ms) late. For each, check whether the deadline
fell inside the most recent completed gate interval and whether
the timer was already at least 10 ms overdue just before release.
These columns overlap. The last column is the fraction of accumulated
late-entry time spent waiting for that gate acquisition, clipping
each interval to the deadline and converting to ms before pooling.

=====  ======  =======  ======  ===========  =============  ==========
Case   Passes  Traps    Late    Inside gate  Overdue by 10  Wait share
=====  ======  =======  ======  ===========  =============  ==========
A      16/16   18825    2033    1102         1755           60.52%
B      16/16   29979    1080    345          746            29.45%
C      16/16   25117    1406    450          1036           28.86%
D      0/16    10595    3534    3060         3455           92.56%
=====  ======  =======  ======  ===========  =============  ==========

For example, in D round four on privileged ARM, CPU 0 reached the
handler 87.886 ms late. Of that delay 87.793 ms overlapped an outer
gate wait. The kernel masks interrupts throughout this acquisition.
In B round four on protected RV32, CPU 0 reached the handler 130.720 ms
late, but 121.015 ms had elapsed before the most recent request.
An earlier interval or a delay outside the measured span is possible.
Time while the host deschedules a vCPU is included. The post-release
sample precedes actual IRQ restoration. These data neither measure
continuous host execution nor attribute every delay to the gate.

**Startup control.** Protected CPU 0 arms the timer before publishing
the clock frequency to CPU 1. With IRQs masked, it then waits for
both CPUs to install protection. Add the first arrival's lateness,
the ordinal of the worst late tick and time in this barrier to each
row. Repeat each protected ARM gate twice per shift using single-thread
TCG on CPU 10 with icount shifts 3, 4 and 5, align off and sleep off.
Instruction-count time removes dependence on host elapsed time but
still reflects QEMU's choice of virtual CPU execution slices.

At shifts 4 and 5 the worst late tick on CPU 0 was always the first.
At shift 4 the assisted gate recorded 23.642 ms in the barrier and
23.152 ms first-tick lateness. At shift 5 it recorded 22.034 and
21.555 ms respectively. The default gate showed the same pattern.
At shift 3 the first tick was less than 0.001 ms late on both gates.

In a scratch variant, CPU 0 published the clock frequency first,
waited for CPU 1 to finish protection and then started the timer.
CPU 1 waited for shared clock initialization before arming its timer.
CPU 0's first tick was at most 0.0016 ms late, but its wait before
timer startup became 41.6 to 47.9 ms. Both versions passed 10/12.
Both default shift-5 repeats still missed the deadline. A preliminary
misplaced conditional prevented CPU 1 from starting in 12 trials.
Those invalid runs were excluded and the corrected comparison checked
for nonzero timer counts on both CPUs.

Keep the production clock origin unchanged. Moving the barrier would
exclude startup time and did not repair the service failure. Retain
the assisted path as experimental. A full sequence of gate intervals
paired with host scheduling events is needed to explain delays that
precede the final request. No hardware latency bound follows.

Consecutive gate intervals and pending timers, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Follow NXR-SIM-SMP-003 and NXR-SERVICE-009 at 516e466. In a
disposable copy of each SMP image measure every *completed* outer
gate interval on the local CPU between the current timer deadline
and the next C++ timer entry. Clip request, grant and release times
to the deadline. Include a previous timer trap if it has already
programmed the new deadline and runs past it. Exclude the incoming
timer's own gate acquisition. Sum waits, ownership and release time.
Time left over includes code outside completed spans, probe overhead,
assembly and any host descheduling during those gaps.

After each outer release examine the intended interrupt mask in the
saved state or return frame. When IRQs should become enabled, sample
RV32 mip and mie for MTIP and MTIE or ARM CNTP_CTL_EL0 for an
enabled, unmasked timer whose condition is met. This precedes the
actual restore. It does not establish delivery at the interrupt
controller or prove that interrupts were continuously masked. Publish
only complete chains under the gate and snapshot both CPUs before
printing. Count late entries at least 10 ms after their deadline.

Run one cycle of the four batch orders above for each diagnostic
build. In the first run all 128 CPU records passed the count and
interval-sum checks. The table gives the number of late entries with
at least two completed intervals, and total wait time as a percentage
of summed lateness after converting both clocks to milliseconds.

=====  ======  =======  ======  =========  ==========
Case   Passes  Traps    Late    Multiple   Wait share
=====  ======  =======  ======  =========  ==========
A      16/16   18250    783     246        60.01%
B      16/16   27319    562     273        38.52%
C      16/16   25095    848     346        34.68%
D      0/16    13737    3334    242        94.26%
=====  ======  =======  ======  =========  ==========

The worst C entry (round four, protected RV32 CPU 0, timer entry
189) was 80.533 ms late. A single wait overlapped 80.095 ms. In D
most late entries likewise did not require repeated acquisitions.
In a separate serialized replay on CPU 10 with single-thread TCG
and icount shifts 3, 4 and 5, the assisted build passed 12/12 and
the default passed 7/12. These timings depend on simulator scheduling.

**What happened after the first pending sample.** Repeat with an
extra timestamp immediately after observing the timer condition
and classify the next completed interval. The second build again
passed 16/16 in A, B and C and 0/16 in D. Its 128 CPU records passed
the consistency checks. In 1315 of 1435 late entries the timer was
observed pending before a planned unmask. Of those, 93 had another
completed interval before timer entry. All 93 first intervening
intervals handled a rescheduling IPI. In 34 cases the remaining
delay after the sample reached 10 ms with an intervening IPI.
This association does not identify the IPI's own execution cost.
In D the entire period after that first pending sample contributed
4.19% of late-entry delay. Waiting for gate ownership contributed
93.44%. Do not add these percentages because they can overlap.

**ARM priority control.** An exploratory priority change also changed
the instruction layout. Discard that comparison for causal attribution.
Instead load PPI 30 priority from a volatile constant in both builds.
Use 0x80 (equal to rescheduling SGI 1) or 0x60 (timer preferred).
SGI 2 remains at 0. Verify with cmp -l that each of the four flat
binary pairs differs in exactly one byte (octal 200 versus 140).
Only these matched pairs contribute to the following results.

Run each gate and priority with both user settings concurrently,
restricted to CPU pair 4,5, for four rounds, alternating priority
order between rounds. With equal priority four late entries had
another completed interval after the pending sample. With the timer
preferred none did. Default passed 0/8 at each priority, assisted
8/8 at each. Repeat serially on CPU 10 for icount shifts 3, 4 and 5.
Default passed 5/6 per priority and assisted 6/6 per priority. The
default's 31 intervening IPI cases at equal priority fell to zero.
The protected default shift-5 failure still occurred at tick 7014
with client progress 108 and 116 in both images. All 112 matched
CPU records passed the consistency checks.

Keep production priorities unchanged. IPI ordering contributed to
some individual delays. Removing that ordering did not fix the
misses. The next measurement should pair timer entry with completion
of the incoming handler's own acquisition and the selected task's
return to execution. This test covers pre-entry delay only. The
simulator, probe and host load all affect the schedule. No hardware
or worst-case latency claim follows.

From timer expiry to a resumed sleeper, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

At ff40133 repeat the four batch orders from the extended SMP
comparison twice, with unchanged images and separate Linux-local
logs. The two unpinned cases and restricted assisted case each
passed 32/32. The restricted default passed 4/32. The other 28
reported deadlines. The eight input hashes verified. This is a
simulation investigation of NXR-SIM-SMP-003 and NXR-SERVICE-009.
Both remain draft. No workload deadline was relaxed.

**Following the task.** A disposable SMP-only probe follows completed
kernel sleep_for(1) calls by thread pointer, including switches across
CPUs. Sample at registration, after the shared clock advances the
sleeper to ready, at selection, just before releasing the scheduler
gate and immediately after the synchronous reschedule instruction
returns in the caller. The last read is inside sleep_for, before
restoring the previous IRQ mask. It excludes subsequent application
work. The origin is the later of registration and the next shared
deadline, so time already lost before registration is excluded.
Direct user-mode sleeps and unfinished sleeps are outside this sample.

Run one cycle of the four batch orders. All 256 CPU and sleeper
records passed time ordering, count and sum checks. A, B and C each
passed 16/16 while D missed 16/16. The first column counts completed
sleeps delayed by at least 10 ms. Pool only those delays after
converting both timer frequencies to milliseconds. The shares below
are for the time before ready, ready to selection, selection to the
gate release path and finally return to the resumed sleeper.

=====  =============  =======  =========  ========  ========
Case   Late/all       Ready    Selection  Release   Return
=====  =============  =======  =========  ========  ========
A      63/24168       48.39%   50.97%     0.55%     0.08%
B      128/28603      32.47%   67.09%     0.18%     0.26%
C      35/27627       18.29%   80.64%     1.02%     0.05%
D      154/3441       22.98%   76.86%     0.11%     0.05%
=====  =============  =======  =========  ========  ========

In D round one on privileged ARM, the longest completed wake took
204.524 ms. CPU 1 spent 202.066 ms between the observed ready state
and selection. The selected task resumed about 14 microseconds later.
Across timer traps in D, 12359 of 15762 reached the end of scheduling
at least 10 ms late. Of accumulated late time, 47.03% preceded C++
entry, 51.64% was between entry and gate acquisition, 1.23% between
acquisition and selection and 0.10% after selection up to the final
sample before release. Timer and sleeper intervals can overlap.
Single-thread TCG controls with icount shifts 3, 4 and 5 on CPU 10
passed 12/12 assisted and 9/12 default.

**Clock experiment.** One-tick sleeps sometimes registered when
shared_deadline was already due (2722 of 3441 completions in D).
Try reconciling the shared clock in a rescheduling IPI while the
handler already owns the gate, retaining the local timer interrupt.
Use a volatile toggle with the same clock read in both builds.
The eight pairs of flat images differed by one byte each. For four
rounds on CPUs 4 through 7 run default then assisted, alternating
toggle order by round. Both default configurations missed 16/16,
although the enabled case advanced the clock in 1457 IPIs for
10707 logical ticks. Both assisted configurations passed 16/16.
This experiment did not justify a production clock change.

**Why a ready thread waited.** Use a separate copy of the stage probe
to count eligible decisions between ready and selection without
calling pick a second time. Compare effective priorities only when the
thread could run on the selecting CPU. A preliminary classification
omitted priority 5 and was excluded. After adding the recycling worker,
all 93321 completed sleeps reconciled by base priority across the four
cases. A, B and C passed 16/16 each. D passed 0/16.

In D, 303 client waits from ready to selection took at least 10 ms
(147 at priority 2 and 156 at priority 3). Every one included a
selection of higher-priority work. No eligible decision passed over
a ready client for an equal or lower priority. In round four on
protected RV32, CPU 1 made its first eligible choice after 0.125 ms,
selected higher-priority work 16 times and selected the client after
414.829 ms. This is consistent with fixed priority scheduling. By
contrast only four of the 166 priority-4 service waits of at least
10 ms included an intervening eligible choice. For 155 of those
166 waits the other CPU had published readiness.

**Priority experiment.** From clean protected images change only the
workload, using a volatile byte to select original client priorities
3 and 2 or priority 4 for both clients. Keep service priorities at 4.
All four flat binary pairs differed at exactly one byte. In four
rounds run one guest per architecture together on CPU pair 4,5,
default then assisted, alternating priority setting order per round.
At each setting default passed 0/8 and assisted 8/8. In serialized
controls on CPU 10 at shifts 3 through 5, default passed 5/6 with
original priorities and 4/6 with equal priorities. Assisted passed
6/6 at both settings. Keep the original priorities.

These are distinct samples, with other host jobs and some concurrent
builds. Probes perturb timing and do not measure hardware latency.
The evidence separates two effects. Clients repeatedly lose to
higher-priority work, while many service threads wait for their
first eligible decision. Neither clock reconciliation on IPI nor
equalizing client priorities repaired the overload failure. To
investigate the latter delay, follow remote ready publication through
IPI delivery and the destination CPU's next opportunity to schedule.

Remote wake-up through the first eligible decision, 2026-12-12
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

At 95b4fa2 use the same dual I/O configurations, Clang 19.1.1 and
QEMU 8.2.2 on the 12-logical-CPU WSL host. Keep the 7000-tick
deadline and ten-second external timeout. Repeat the four orders
from the extended comparison once. Unmodified images passed 16/16
each in A (default unpinned), B (assisted unpinned) and C (assisted
on logical CPUs 4 through 7). D (default on the same four CPUs)
passed 4/16. The eight input image hashes verified.

**Attribution.** In a disposable SMP-only build at the same revision,
track each pinned priority-4 service made ready by the opposite CPU
following a one-tick sleep. One record per destination suffices
because this workload pins exactly one service to each CPU. Under
the gate record when the scheduler publishes readiness, the beginning
and end of its first reschedule write, and when the sender reaches
the outer release. On the destination record trap entry, grant and
the first eligible selection. An unrelated API entry is not a
scheduling decision. Snapshot both CPU rows under the gate before
printing. An unfinished wake at shutdown is outside the sample.

Classify decisions taking at least 10 ms from readiness as late.
When the receiving trap overlaps the sender, attribute the overlap
through the pre-unlock sample to the sender. Count the remaining
time to grant from the later of that sample and destination trap
entry. This includes the sender's actual unlock and any descheduling.
The trap may be an unrelated timer. A request does not establish
which interrupt caused the next decision.

=====  ======  =========  ======  ============  =========  =========
Case   Passes  Decisions  Late    Already in    Timer      IPI
=====  ======  =========  ======  ============  =========  =========
A      16/16   6326       2       0             1          1
B      16/16   10628      18      3             5          13
C      16/16   9194       2       1             2          0
D      0/16    1504       62      43            46         16
=====  ======  =========  ======  ============  =========  =========

All 128 destination rows passed event ordering, reason totals and
duration checks. The last three columns cover late decisions only.
Already in means the destination reached C++ trap entry by the time
the service became ready. Timer and IPI classify the deciding trap.
Each late decision selected the service immediately. In D, 70.17%
of aggregate late delay was in the remaining interval to gate grant
(77.79% on ARM and 64.42% on RV32). Only one D event had both an
IPI entry after the write and at least 10 ms between write completion
and entry. The worst D event was different. In round four on protected
RV32, CPU 1 took 34.429 ms to select the service, including 33.756 ms
after acquiring the gate. Host time off CPU is included. This is not
a measurement of uninterrupted kernel execution.

**Suppressing repeated requests.** Use a volatile byte to select
one of four policies in probe builds. Policy 0 observes only. Policy
1 skips sending to a CPU which has announced trap entry and has yet
to acquire the gate. It clears the announcement under the gate.
Policy 2 skips sending if a gate-protected request flag is still set
from an earlier send. The destination clears it in the IPI handler.
Policy 3 applies both tests in that order. Do not suppress the
separate gate handoff. This experiment does not establish a safe
general coalescing protocol.

Each of the 24 flat binary comparisons against policy 0 showed
exactly one changed byte. For each gate and policy run four SMP
guests at once (both user profiles on ARM and RV32) on CPUs 4 through
7. Run the default gate first in each round. For each gate use policy
orders 0132, 1203, 2310 and 3021 in successive rounds. Repeat the
three serialized icount shifts separately on CPU 10. Compare only
within a probe family. Other jobs shared the host and changed load.

All 256 destination rows in the loaded policy trial passed consistency
checks. Attempts count scheduler requests across both gates, before
applying the policy. Writes count actual calls to send_ipi. Clear
counts IPI handlers that saw the software request flag already clear.
In each policy the default missed 16/16 and the assisted gate passed
16/16. Process timing and the number of requests varied between runs.

========  =========  ======  ======  ========
Policy    Attempts   Writes  Clear   RV clear
========  =========  ======  ======  ========
0         20849      20849   300     0
1         21499      17344   49      0
2         19775      10318   0       0
3         19451      7439    0       0
========  =========  ======  ======  ========

The clear-flag cases were all on ARM. In ports/multicore/arm.S the
CPU reads the interrupt acknowledge register before calling rtos_trap.
It writes end-of-interrupt after rtos_trap returns. The software flag
is cleared inside the handler after acquiring the gate. A second SGI
can therefore become pending while the first is active.

**ARM confirmation.** Read the banked SGI 1 source byte in
GICD_SPENDSGIR0 inside the active reschedule handler, while holding
the gate and before end-of-interrupt. Remember the result separately
on each CPU. On the next rescheduling interrupt compare the previous
observation with the current request flag. Use the protected and
privileged profiles together on CPUs 0 and 1 (two ARM guests in
total). Run four rounds, assisted then default, alternating policy
order 0 and 2. In a separate pass run each image serially on CPU 11
with single-thread TCG and icount shifts 3, 4 and 5.

With policy 0 the preceding handler had seen a second pending SGI
in all 464 loaded clear-flag cases (238 default and 226 assisted)
and all 303 serialized cases. Policy 2 recorded neither pending
duplicates nor clear-flag cases. All four ARM flat binary comparisons
differed in one byte. The loaded default passed 2/8 with policy 0
and 0/8 with policy 2. In the serialized ARM subset default passed
5/6 and 4/6 respectively. Assisted passed all 28 in this confirmation.

In the separate four-policy serialized comparison, default passed
7/12, 8/12, 7/12 and 7/12 in policy order. Assisted passed all 48.
All 48 probe ELFs passed the static allocator and initializer symbol
audit and regenerated their corresponding flat images byte for byte.
These are experimental builds. The timing reads and host workload
can alter execution. Repeated interrupts are real in this simulation
but suppressing them did not repair the overloaded default gate.
Keep production scheduling and IRQ behavior unchanged. Before adopting
coalescing, verify progress for wake requests that arrive after
selection but before interrupt return, including the shared RV32 MSIP
path. NXR-SIM-SMP-003 and NXR-SERVICE-009 remain draft.

The 408 primary logs above contain 280 passes and 128 deadline
failures, with no unclassified exits. Do not pool them to estimate
a failure rate. Separately, reapplying the diagnostic patches in a
clean scratch copy reproduced both protected ARM policy-2 SGI images
byte for byte. Six new serialized boots (two gates by three shifts)
reproduced all recorded counters and outcomes, including the default
shift-4 miss at tick 7007. These replays are outside the 408.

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

Protected RV32 AMP timing and diagnostics, issue 5
--------------------------------------------------

`Issue 5 <https://github.com/jeffadickson/rtos/issues/5>`_ remains open.
At ec14bc4 the two concurrent profile loops described above passed
3828/3832 boots. Protected RV32 AMP had three guest deadlines and one
silent CTest timeout in 460 boots. A timeout alone gives no evidence
of the guest's last instruction or progress. Two AMP failure reporters
could interleave bytes because each held its own private election flag.

On 2026-12-13 UTC we repeated the 4140-second admission window twice
under WSL with 12 logical CPUs, CTest 3.28.3, Clang 19.1.1 and QEMU 8.2.2.
All twelve binary images matched ec14bc4. The temporary experiment set
CTest PROCESSORS to 2 for each ordinary I/O case, excluding icount.
Neither profile was pinned. The loops stopped admitting work together
and drained their final batches.

* 03:16:37 UTC, -j2 per profile, up to two guests total. 3122/3124
  passed. Protected RV32 AMP passed 362/364. Batch 331 timed out with
  no UART diagnostic. Batch 335 reached tick 7034 at the receive wait
  with 133 remote rounds complete. WSL CPU pressure (some) over the
  two failing batches was 37.1% and 34.8%. This is system-wide.
* 04:25:59 UTC, -j4 per profile, restoring four concurrent guests.
  5720/5720 passed including 684 protected RV32 AMP boots. Different
  host conditions preclude attributing the difference to concurrency.
  The cost change was discarded. Use -j2 per profile on the committed
  tree to reproduce the original four-guest limit.

For a controlled stressor, run three independent instances of the
protected rv-amp CTest command on host CPU 4 concurrently with timeout
10, draining each trio. Repeat three times per mode. Keep the normal
7000-tick guard. Multi-thread TCG passed 0/9 and single-thread TCG
passed 2/9. With single-thread TCG and
``-icount shift=N,align=off,sleep=off``, shifts 3, 4 and 5 each passed
9/9. Changing the virtual clock changes what is measured. These
replays cannot qualify elapsed-time operation. Service notifications
and a redundant PMP write experiment also failed to eliminate misses.
No experimental scheduling or PMP changes were retained.

For NXR-SERVICE-009 the AMP images now share the progress counters
and terminal election word in the cold-cleared mailbox. Rebuild both
images together. One atomic exchange elects the UART writer. No peer
acknowledgement is needed. A local warm restart preserves the mailbox
and occurs before the first completed remote round. SMP continues to
use shared kernel memory. A host timeout may still leave no report.

Tested examples/io_stress.cpp LF SHA-256
``7a8af4fe0786e339d43ebe9c9c7c99056f6bd8bfdfe1176d660f75d32e929fd3``.
The ordinary and serialized suite passed 20/20. Repeating four pinned
trios at the normal guard gave 12/12 deadline failures, each with one
readable report, both local clients at 160 and remote progress 101 to
126. In disposable builds replacing 7000 with 500, three protected
boots per architecture produced six reports with progress on both
CPUs. Mutating only the counter storage back to private BSS lost the
other CPU's progress in all six. No guest line or branch instrumentation
was used. The two long campaigns preceded the reporting change.

Distinguishing guest deadlines from host timeouts
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The follow-up used 65a53cd, QEMU 8.2.2, CTest 3.28.3 and Clang 19.1.1.
CTest starts its ten-second timer before the guest initializes the
kernel clock. Either vCPU can therefore be below tick 7000 when the
host stops the process. A timeout can also interrupt a UART report.
Check both the guest transcript and the host status.

To observe this distinction, use a fresh 128 MiB RAM file per protected
RV32 AMP machine on Linux tmpfs. Use QEMU memory-backend-file with
share=on as the virt memory backend, debug-threads=on and a separate
pidfile. Sample the RAM read-only and Linux per-vCPU schedstat about
every 20 ms. The following offsets are for these two ELFs only, in
bytes relative to guest RAM at 0x80000000. Recheck symbols and DWARF
before using another build.

* Primary and peer Scheduler.now are at 0x14b14 and 0x100ad2c. Use
  registry index 0 and 1 respectively, with field offset 0x54.
* Relative to the mailbox at 0x2000000, reply head/tail are at 32/64,
  request head/tail at 288/320, and progress and reporter at 520–540.
  Sample as little-endian 32-bit values. Counters can change between
  reads. The two threads' runnable waits can overlap.

In one forced silent timeout, 16 QEMUs shared CPU 4. Both kernels first
showed positive ticks 3.498 seconds after observer start. The last
samples showed 6641 and 6763 ticks, 58 requests, 57 consumed replies,
18 completed remote rounds and no reporter. The primary vCPU accumulated
292 ms running and 6215 ms runnable but waiting. Consumed replies rose
from 38 to 57 over the last quarter second. This guest was progressing.

In a separate comparison, launch 16 copies together with CTest -j16
and taskset each QEMU to CPU 4 or CPUs 0–11. Drain each batch. Alternate
the order across three pairs, starting with CPU 4. Only affinity changed.
One CPU gave 44 failures and four timeouts in 48 boots. Two timeouts
had no reporter and both clocks below 7000. The other two printed
deadlines before CTest cut them off. All 48 boots on CPUs 0–11 passed.
These are observations under induced starvation. No equivalent traces
exist for the original silent timeouts.

The unpinned repeat ran 05:52:17–07:01:19 UTC on 2026-12-13 with the
original 4140-second window and two -j2 loops. Only protected RV32 AMP
used the observer. All 10684 boots passed (1428 privileged and 1243
protected batches of four). All 1243 protected RV32 AMP snapshots
finished with 160 remote rounds, 598894 replies consumed in total and
matching queue heads and tails per boot. Maximum final sampled ticks
were 3335 primary and 3379 peer. All 24 image hashes remained stable.
The observer adds startup and sampling overhead. No worst-case
guarantee or historical root cause follows from this clean run.

AMP clock replay
~~~~~~~~~~~~~~~~

For NXR-SERVICE-010 add ``-DRTOS_AMP_CONTENTION_TESTS=ON`` to the
dual I/O configuration above with AMP included. The option defaults
off and is independent of ``RTOS_SMP_CONTENTION_TESTS``. The six
extra cases use single-thread TCG with instruction-count shifts 3,
4 and 5, align=off and sleep=off. Both images, the 7000-tick check,
UART markers and ten-second CTest timeout are unchanged. Keep the
ordinary elapsed-time results separate.

.. code-block:: bash

   test -d "$build" || exit 1
   ctest --test-dir "$build" -j2 -R 'amp-icount' --repeat until-fail:5 --output-on-failure
   ctest --test-dir "$build" -j2 -E icount --output-on-failure

With both options on, the two profiles passed 32/32 cases and 60/60
additional AMP replays. All 12 binary images matched the earlier
builds. Removing the RV32 peer loader in an isolated shift-3 test
produced a timeout. Configuring AMP replay without I/O, with SMP only
or with an unknown mode was rejected. With AMP replay off the legacy
test commands matched. These checks exercise CMake registration and
guest behavior. No firmware line or branch coverage was measured.

Dual-profile IO soak
~~~~~~~~~~~~~~~~~~~~

For issue 5, run one ``Rtos.Tools io-soak`` process for the two build
trees. It shares one budget across CTest invocations. A queued case
waits outside its own ten-second CTest timeout. No guest clocks, 7000-tick
checks or retries change. Independent CTest commands remain available
for deliberately oversubscribed controls.

Use the dual I/O build commands above with both architectures, both AMP
and SMP, ``RTOS_USER_MODE=OFF`` in one tree and ``ON`` in the other.
The runner reads the CMake caches. Use ON/OFF spellings and an existing
output directory outside both builds. The following assumes a managed
host build from :doc:`multicore` and CTest 3.22 or later.

.. code-block:: bash

   for dir in "$host" "$off" "$on" "$results"; do test -d "$dir" || exit 1; done
   cmake --build "$host" --target rtos_tools -j2 || exit 1
   tool="$host/managed-tools/Rtos.Tools/Rtos.Tools.dll"
   test -f "$tool" || exit 1
   dotnet "$tool" io-soak --privileged "$off" --protected "$on" \
     --output "$results" --seconds 4140

Alternatively pass ``--batches N`` for N batches per profile. Both bounds
must be positive and only one can be specified. The time window covers
admission. A final batch can finish later. The runner budgets one guest
per two processors reported by .NET at startup, rounded down and
clamped to 1–4. At one guest the profiles alternate. At two each gets
one slot. At three the protected profile gets two. At four both get two,
preserving the original concurrency. A short run missing either profile
fails. Use ``--max-guests 1`` through ``4`` to lower the limit on a busy
host. Do not override DOTNET_PROCESSOR_COUNT. The budget does not reserve
CPUs, detect unrelated load or coordinate independent runner processes.

Each new output directory contains run.txt, the initial SHA-256 list,
and CTest logs and JUnit reports by profile and sequence. Each batch must
report exactly four executed cases, each with a single NexRT PASS marker.
Failures remain failures even if later batches pass. The outer 60-second
guard bounds a stuck CTest process and its pipes. A runner error can
leave partial evidence. Check the command exit status and final summary.
The image check compares endpoints only. Avoid rebuilding while testing.

Admission verification, 2026-12-13 UTC
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Tested on base 799ebb3 with the runner added. The Linux x64 Native AOT
build used .NET SDK 10.0.402, CTest 3.28.3 and QEMU 8.2.2. With the
original protected RV32 AMP command repeated under sixteen distinct
CTest names on host CPU 4, three alternating paired rounds passed
0/48 at -j16 and 48/48 at -j1. PROCESSORS 2 and PROCESSOR_AFFINITY
alone still launched four simultaneous instances on that CPU, all of
which missed the deadline. The runner controls actual batch concurrency.

With both profiles pinned to CPU 4, alternate the two methods across
four paired rounds. Start with two simultaneous CTest commands at
``-j2 -E icount``, then one native runner invocation with ``--batches 1``.
Reverse order each round. Direct CTest passed 25/32. All four protected
RV32 AMP cases missed their deadlines at 104, 101, 99 and 108 remote
rounds. Three protected RV32 SMP cases also missed. The runner passed
32/32 with the same inputs and unchanged per-guest deadlines.

With ``taskset -c 4`` applied to the native runner and ``--seconds 4140``,
admission began at 07:37:03.974 UTC. The campaign drained after 4146.229
seconds. Both profiles completed 409 batches each. All 3272 cases passed.
The 818 batch intervals did not overlap, all started before the cutoff
and all twelve loaded image hashes were unchanged. Maximum CTest times
in seconds across both profiles were 2.010 ARM AMP, 1.325 ARM SMP,
3.301 RV32 AMP and 2.629 RV32 SMP (rounded up to milliseconds).
Separate three-batch runs passed 24/24 each with one and twelve CPUs.
The latter still allowed four concurrent guests. This addresses excess
admission by the harness. It cannot prove the cause of every historical
miss or guarantee progress when other workloads starve QEMU.

Negative tests removed the peer loader, paused QEMU with -S, omitted
one CTest case, swapped a profile, and expired admission before the
second profile. All campaigns returned failure. The tooling self-test
uses seed 0x5150 for processor counts and exercises malformed reports.
Four isolated mutations to slot arithmetic, case count, output and status
validation were detected. The host suite passed 57/57. Coverlet console
10.1.0 on the managed IoSoak class measured 99/102 lines and 100/118
branches. This excludes native code, firmware and unexecuted error paths
from any conformance claim. No byte-stream fuzzing was performed.
