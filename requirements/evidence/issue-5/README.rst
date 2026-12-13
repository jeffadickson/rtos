Protected RV32 AMP timeout record
=================================

NXR-SERVICE-009 and NXR-SERVICE-010, 2026-12-13 UTC. These are frozen
experiment inputs for 65a53cd and a single observed timeout. They are
outside the product build. See docs/services.rst for interpretation.

* Watch.cs.txt launched the pinned CTest fixture. timeout.csv is case
  rv14 from a 16-guest run on logical CPU 4. CTest printed Timeout at
  9.93 seconds. The spread comparison replaced the taskset argument 4
  with 0-11. The command logged CTest lines at observer receipt.
* Campaign.cs.txt used the trusted generated CTestTestfile.cmake from
  the protected dual build. It ran one four-case batch. Only RV32 AMP
  used the file-backed RAM observer. The concurrent privileged loop
  used the unmodified CTest suite excluding icount.

The source files were built individually as Program.cs in separate
.NET 10 console projects (Release, implicit usings and nullable enabled)
on Ubuntu 24.04 WSL, SDK 10.0.402, without external packages. Each
executable takes the original protected ports/multicore build directory,
a new empty private directory created with mktemp under /dev/shm and
a guest count (1–16 for Watch, exactly 1 for Campaign). Check these
directories before use. Allow 128 MiB of tmpfs per guest. QEMU and
taskset are in /usr/bin. The observer removes its temporary RAM after
CTest drains. Use only trusted build inputs. These recorded programs
check the two ELF hashes and refuse other builds. A change in debug
paths alone can change the hashes. Do not reuse their offsets for a
different image without checking symbols and field layout.

CSV ms is elapsed time from just before launching CTest. Tick fields
are 1 kHz logical clocks. The four queue counters are reply head,
reply tail, request head and request tail. fs and net count sweeps.
p0, p1 and remote count completed client rounds. The reporting word
marks election of a terminal writer, not completion of UART output.
run and wait are cumulative nanoseconds from Linux schedstat. Empty
cells mean the thread was unavailable. Adjacent rows may sample
different intervals and the clocks and mailbox are read separately.
No interpolation or attribution to a particular scheduled task is valid.
