Compiler selection and protected dispatch
=========================================

NXR-DIALECT-001
---------------

Use a fresh build directory for each compiler and target. The normal
CMake project probes the C++26 flag in ``AUTO`` and falls back to C++20.
The standalone dual and protection projects invoke Clang directly and
default to C++20. Pin ``RTOS_CXX_STANDARD`` to 20, 23 or 26 to request a
specific dialect. An unsupported explicit choice fails configuration or
compilation. Use the same setting in every translation unit.

.. code-block:: sh

   cmake -S . -B out20 -G Ninja -DCMAKE_CXX_COMPILER=clang++-19 -DRTOS_CXX_STANDARD=20 -DRTOS_NATIVE_TOOLS=OFF
   cmake --build out20 -j4
   ctest --test-dir out20 -j4 --output-on-failure

Keep the existing freestanding vocabulary and namespace. The kernel cannot
assume a hosted standard library or dynamic allocation. Feature tests select
pack indexing and richer diagnostics where available. Use ``at(i,j)`` for
portable two-index access. Multidimensional subscripts require compiler
support. Flag acceptance alone does not establish full C++26 conformance.

NXR-DUAL-USER-001
-----------------

.. code-block:: sh

   cmake -S . -B isolated -G Ninja -DRTOS_TARGET_ID=qemu-virt-dual -DRTOS_USER_MODE=ON -DRTOS_CXX_STANDARD=20
   cmake --build isolated -j4
   ctest --test-dir isolated -j4 --repeat until-fail:25 --output-on-failure

``examples/isolated_dual.cpp`` exercises both schedulers. Each SMP CPU
runs pinned users. Each AMP kernel runs its own set and reports completion.
Two normal tasks must finish and four forbidden stores to kernel data or a
peer stack must quarantine the writers. Two additional tasks execute an
undefined instruction. The supervisor checks a sentinel and verifies
the saved store addresses and absence of stale addresses on other faults.
See :doc:`multicore` for the expanded test results.

AArch64 uses per-CPU EL1 tables with local translation invalidation on
permission changes. EL0 sees shared RX code and the upper 4 KiB of an
8 KiB aligned stack allocation. Exceptions save state on a trusted stack.
RV32 uses per-hart locked guards and switches PMP entries 12 and 13.
Keep the guard budget within the implemented PMP count. Privileged AMP
kernels remain mutually trusted. These tests do not cover arbitrary user
migration, TLS, DMA isolation or noncoherent caches.

NXR-CLIC-001
------------

The optional RV32 single-CPU software port targets the
`CLIC draft v0.9 <https://github.com/riscv/riscv-fast-interrupt/blob/v0.9/src/clic.adoc>`_.
Leave ``RTOS_CLIC_BASE`` zero on ordinary CLINT systems. Supply the byte
address of ``clicintip[0]`` and a line count ``RTOS_IRQ_LINES`` from 17 to
1024 for a compatible controller. The BSP supplies trigger modes, routing,
level configuration and threshold. Handlers acknowledge peripheral sources.
Timer ID 7 and peripheral IDs from 16 use machine-mode selective vectoring.
All table entries point to one assembly prologue. The port checks mtvec
mode 3 and mtvt readback, disables nesting and rejects nonzero previous
levels and vector fetch faults. Do not enable this on the QEMU virt model.

Verification scope
------------------

* All 54 host tests passed in each configuration. GCC 13 AUTO selected
  C++20. Clang 19 ran explicit C++20, explicit C++23 and AUTO C++26.
  On a disposable C++20 source copy the NexRT.Mutate command
  ``run SOURCE BUILD --suite services2`` killed 6/6 mutants and
  ``run SOURCE BUILD --suite lifecycle`` killed 5/5, including checks
  for truncated interrupt IDs and missing vector selection.
* Both C++20 and C++26 passed 100 dual QEMU runs each (25 per architecture
  and scheduler) and six ELF audits each. The single-CPU protection matrix
  passed 50 runs per architecture. C++17 and dual CLIC configurations failed
  as expected.
* Clang 19 linked an RV32IM Zicsr C++20 image with 64 lines and a synthetic
  base of ``0x28001000``. GCC cross-compiled the kernel. Host register
  tests include all 4096 cause IDs. The dispatch fixture checks the kernel
  path. No controller delivery, vector fetch or physical board was exercised.
* LLVM 19 line / branch coverage by individual host executable was
  100% / 75% for ``rtos_clic.hpp`` in services, 50.17% / 40.97% for
  ``kernel.cpp`` in clic_dispatch and 46.99% / 63.64% for
  ``rtos_cpp26.hpp`` in cpp26_features. Compile-time checks and target
  assembly are outside these runtime measurements.
* Tested source SHA-256 for ``src/kernel.cpp`` was
  ``f6dcfca4015934dbd2667c00e876dba68c3b426a25da90db0867049ace69e774``.
  Requirements remain draft. See :doc:`services` and :doc:`protection`
  for the underlying service and single-CPU campaigns.
