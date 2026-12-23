# Host-only verification. Firmware consumers do not depend on these model libraries.
function(rtos_memcheck target name)
  if(RTOS_HOST_VALGRIND)
    add_test(NAME memcheck_${name} COMMAND ${NXR_VALGRIND_EXECUTABLE}
      --tool=memcheck --error-exitcode=99 --leak-check=full --show-leak-kinds=all
      --errors-for-leak-kinds=definite,indirect,possible --track-origins=yes
      $<TARGET_FILE:${target}> ${ARGN})
    set_tests_properties(memcheck_${name} PROPERTIES TIMEOUT 120 LABELS memcheck)
    if(NXR_VALGRIND_LIB)
      set_tests_properties(memcheck_${name} PROPERTIES ENVIRONMENT "VALGRIND_LIB=${NXR_VALGRIND_LIB}")
    endif()
  endif()
endfunction()
function(rtos_host_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /UNDEBUG)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -UNDEBUG)
  endif()
endfunction()

option(RTOS_HOST_COVERAGE "Instrument host tests for kernel line and branch coverage" OFF)
if(RTOS_HOST_COVERAGE)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(NXR_COV_FLAGS --coverage -O0 -g)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(NXR_COV_FLAGS -fprofile-instr-generate -fcoverage-mapping -O0 -g)
  else()
    message(FATAL_ERROR "RTOS_HOST_COVERAGE requires GNU or Clang")
  endif()
endif()

function(rtos_host_test target)
  cmake_parse_arguments(T "SYNC;LOGGING" "NAME" "SOURCES;LIBRARIES" ${ARGN})
  if(T_UNPARSED_ARGUMENTS OR NOT T_NAME OR NOT T_SOURCES)
    message(FATAL_ERROR "Invalid host test declaration: ${target}")
  endif()
  add_executable(${target} ${T_SOURCES})
  target_include_directories(${target} PRIVATE include src tests)
  if(T_SYNC OR T_LOGGING)
    target_compile_definitions(${target} PRIVATE RTOS_SYNC=1)
  endif()
  if(T_LOGGING)
    target_compile_definitions(${target} PRIVATE RTOS_LOGGING=1)
  endif()
  if(T_LIBRARIES)
    target_link_libraries(${target} PRIVATE ${T_LIBRARIES})
  endif()
  if(RTOS_HOST_COVERAGE)
    target_compile_options(${target} PRIVATE ${NXR_COV_FLAGS})
    target_link_options(${target} PRIVATE ${NXR_COV_FLAGS})
  endif()
  rtos_host_warnings(${target})
  add_test(NAME ${T_NAME} COMMAND ${target})
  set_tests_properties(${T_NAME} PROPERTIES TIMEOUT 120)
  rtos_memcheck(${target} ${T_NAME})
endfunction()

# Build the shared synchronization model once, instead of recompiling it per fixture.
add_library(rtos_sync_model STATIC src/sync.cpp src/mutex.cpp)
target_include_directories(rtos_sync_model PRIVATE include src)
target_compile_definitions(rtos_sync_model PRIVATE RTOS_SYNC=1)
if(RTOS_HOST_COVERAGE)
  target_compile_options(rtos_sync_model PRIVATE ${NXR_COV_FLAGS})
  target_link_options(rtos_sync_model INTERFACE ${NXR_COV_FLAGS})
endif()
rtos_host_warnings(rtos_sync_model)

if(DOTNET_EXECUTABLE)
  add_test(NAME tooling COMMAND ${rtos_tools_COMMAND} self-test)
  add_test(NAME evidence_tool COMMAND ${evidence_tool_COMMAND} self-test)
  set_tests_properties(evidence_tool PROPERTIES TIMEOUT 30)
  add_test(NAME flagship_tool COMMAND ${flagship_tool_COMMAND} self-test)
  set_tests_properties(flagship_tool PROPERTIES TIMEOUT 30)
endif()
rtos_host_test(memory_test NAME memory SOURCES tests/memory.cpp src/memory.cpp LIBRARIES rtos_options)
if(MSVC)
  target_compile_options(memory_test PRIVATE /Oi-)
else()
  target_compile_options(memory_test PRIVATE -fno-builtin)
endif()
rtos_host_test(scheduler_test NAME scheduler SOURCES tests/scheduler.cpp LIBRARIES rtos_options)
rtos_host_test(idle_balance_test NAME idle_balance SYNC SOURCES tests/idle_balance.cpp)
target_compile_definitions(idle_balance_test PRIVATE RTOS_CPU_COUNT=2 RTOS_SMP=1
  RTOS_TRACE=1 RTOS_STARVATION_TICKS=32)
if(RTOS_SYNC)
  target_sources(scheduler_test PRIVATE src/sync.cpp)
endif()
rtos_host_test(hw_sched_model_test NAME hw_sched_model SOURCES tests/hw_sched_model.cpp LIBRARIES rtos_options)
if(RTOS_SYNC)
  target_sources(hw_sched_model_test PRIVATE src/sync.cpp)
endif()
if(RTOS_ETHERNET)
  rtos_host_test(ethernet_test NAME ethernet SOURCES tests/ethernet.cpp LIBRARIES rtos_ethernet)
endif()
if(RTOS_WEB)
  rtos_host_test(web_test NAME web SOURCES tests/web.cpp LIBRARIES rtos_web)
endif()
if(RTOS_ETHERNET AND RTOS_WEB)
  rtos_host_test(pico2w_stacks_test NAME pico2w_stacks
    SOURCES tests/pico2w_stacks_test.cpp drivers/pico2w/net_stack.cpp drivers/pico2w/ble_stack.cpp
    LIBRARIES rtos_ethernet rtos_web)
  target_include_directories(pico2w_stacks_test PRIVATE drivers/pico2w)
  rtos_host_test(esp32p4_hosted_test NAME esp32p4_hosted
    SOURCES tests/esp32p4_hosted_test.cpp drivers/esp32p4/esp_hosted_c6.cpp drivers/pico2w/net_stack.cpp drivers/pico2w/ble_stack.cpp
    LIBRARIES rtos_ethernet rtos_web)
  target_include_directories(esp32p4_hosted_test PRIVATE drivers/esp32p4 drivers/pico2w)
endif()
rtos_host_test(esp32s3_osi_test NAME esp32s3_osi SYNC
  SOURCES tests/esp32s3_osi_test.cpp drivers/esp32s3/esp_wifi_ble_osi.cpp
  LIBRARIES rtos_sync_model)
target_include_directories(esp32s3_osi_test PRIVATE drivers/esp32s3)
rtos_host_test(static_test NAME static_storage SOURCES tests/static.cpp LIBRARIES rtos_options)
rtos_host_test(sync_test NAME synchronization SYNC SOURCES tests/sync.cpp LIBRARIES rtos_sync_model)
rtos_host_test(queue_test NAME ipc_queue_atomic SYNC SOURCES tests/queue.cpp LIBRARIES rtos_sync_model)
rtos_host_test(mutex_test NAME mutex_inheritance SYNC SOURCES tests/mutex.cpp LIBRARIES rtos_sync_model)
rtos_host_test(log_test NAME queued_printf LOGGING SOURCES tests/log.cpp src/log.cpp LIBRARIES rtos_sync_model)
rtos_host_test(log_edges_test NAME queued_printf_edges LOGGING SOURCES tests/log_edges.cpp src/log.cpp LIBRARIES rtos_sync_model)
rtos_host_test(sync_edges_test NAME synchronization_edges SYNC SOURCES tests/sync_edges.cpp LIBRARIES rtos_sync_model)
rtos_host_test(sync_deadlines_test NAME synchronization_deadlines SYNC SOURCES tests/sync_deadlines.cpp LIBRARIES rtos_sync_model)
rtos_host_test(public_api_test NAME ipc_public_api SYNC SOURCES tests/public_api.cpp LIBRARIES rtos_sync_model)
rtos_host_test(stack_watermark_test NAME stack_watermark SOURCES tests/stack_watermark.cpp)
if(RTOS_DMA)
  rtos_host_test(dma_test NAME dma_ownership SYNC SOURCES tests/dma.cpp LIBRARIES rtos_dma rtos_sync_model)
else()
  rtos_host_test(dma_test NAME dma_ownership SYNC SOURCES tests/dma.cpp src/dma.cpp LIBRARIES rtos_sync_model)
  target_compile_definitions(dma_test PRIVATE RTOS_DMA=1)
endif()
rtos_host_test(ipc_random_test NAME ipc_random_seed_1 SYNC SOURCES tests/ipc_random.cpp LIBRARIES rtos_sync_model)
foreach(seed IN ITEMS 42 3735928559 4294967295)
  add_test(NAME ipc_random_seed_${seed} COMMAND ipc_random_test ${seed})
  set_tests_properties(ipc_random_seed_${seed} PROPERTIES TIMEOUT 120)
  rtos_memcheck(ipc_random_test ipc_random_seed_${seed} ${seed})
endforeach()
rtos_host_test(ipc_wait_order_test NAME ipc_wait_order SYNC SOURCES tests/ipc_wait_order.cpp LIBRARIES rtos_sync_model)
rtos_host_test(safe_concurrency_test NAME safe_concurrency SYNC SOURCES tests/safe_concurrency.cpp LIBRARIES rtos_sync_model)
rtos_host_test(smp_selection_test NAME smp_selection SOURCES tests/smp_selection.cpp)
target_compile_definitions(smp_selection_test PRIVATE RTOS_CPU_COUNT=2 RTOS_SMP=1)
# Match Thread layout across the trap fixture and synchronization implementation.
rtos_host_test(clic_dispatch_test NAME clic_dispatch SOURCES tests/clic_dispatch.cpp)
target_include_directories(clic_dispatch_test PRIVATE tests/port_model)
target_compile_definitions(clic_dispatch_test PRIVATE RTOS_TEST_CLIC_PORT=1 RTOS_CLIC_BASE=0x28001000 RTOS_IRQ_LINES=64)
rtos_host_test(services_test NAME services SYNC SOURCES tests/services.cpp src/sync.cpp src/mutex.cpp)
target_compile_definitions(services_test PRIVATE RTOS_POLL=1 RTOS_IRQ_LINES=64)
rtos_host_test(lifecycle_test NAME lifecycle SYNC SOURCES tests/lifecycle.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(lifecycle_test PRIVATE tests/port_model)
target_compile_definitions(lifecycle_test PRIVATE RTOS_THREAD_POOL=1 RTOS_NOTIFY_SLOTS=4 RTOS_STACK_WATERMARK=1)
rtos_host_test(trap_review_test NAME trap_review SYNC SOURCES tests/trap_review.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(trap_review_test PRIVATE tests/port_model)
target_compile_definitions(trap_review_test PRIVATE RTOS_TRACE=1 RTOS_STACK_WATERMARK=1
  RTOS_TICKLESS=1 RTOS_BUDGET_WATCHDOG=1)
rtos_host_test(thread_watcher_test NAME thread_watcher SYNC SOURCES tests/thread_watcher_test.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(thread_watcher_test PRIVATE tests/port_model)
target_compile_definitions(thread_watcher_test PRIVATE RTOS_BUDGET_WATCHDOG=1 RTOS_STARVATION_TICKS=16
  RTOS_TRACE=1 RTOS_THREAD_POOL=1 RTOS_NOTIFY_SLOTS=4 RTOS_STACK_GUARD=1)
rtos_host_test(preemption_threshold_test NAME preemption_threshold SYNC SOURCES tests/preemption_threshold_test.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(preemption_threshold_test PRIVATE tests/port_model)
target_compile_definitions(preemption_threshold_test PRIVATE RTOS_TRACE=1 RTOS_ROUND_ROBIN=1 RTOS_STACK_GUARD=1)
rtos_host_test(integrity_check_test NAME integrity_check SYNC SOURCES tests/integrity_check_test.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(integrity_check_test PRIVATE tests/port_model)
target_compile_definitions(integrity_check_test PRIVATE RTOS_INTEGRITY_CHECK=1 RTOS_TRACE=1 RTOS_ROUND_ROBIN=1
  RTOS_STACK_GUARD=1 RTOS_BUDGET_WATCHDOG=1 RTOS_POOL=1 RTOS_WORKQUEUE=1)
rtos_host_test(posix_pthreads_test NAME posix_pthreads SYNC SOURCES tests/posix_pthreads_test.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(posix_pthreads_test PRIVATE tests/port_model middleware/posix_pthreads/inc middleware/posix_pthreads/src)
target_compile_definitions(posix_pthreads_test PRIVATE RTOS_INTEGRITY_CHECK=1 RTOS_TRACE=1 RTOS_ROUND_ROBIN=1 RTOS_STACK_GUARD=1)
rtos_host_test(kernel_coverage_test NAME kernel_coverage SYNC SOURCES tests/kernel_coverage_test.cpp src/sync.cpp src/mutex.cpp)
target_include_directories(kernel_coverage_test PRIVATE tests/port_model)
target_compile_definitions(kernel_coverage_test PRIVATE RTOS_INTEGRITY_CHECK=1 RTOS_TRACE=1 RTOS_ROUND_ROBIN=1
  RTOS_STACK_GUARD=1 RTOS_BUDGET_WATCHDOG=1 RTOS_POOL=1)
rtos_host_test(timer32_compact_test NAME timer32_compact SOURCES tests/timer32_compact_test.cpp)
target_include_directories(timer32_compact_test PRIVATE tests/port_model)
target_compile_definitions(timer32_compact_test PRIVATE RTOS_TIMER_64=0 RTOS_THREAD_NAMES=0
  RTOS_METRICS=0 RTOS_STACK_GUARD=0 RTOS_ROUND_ROBIN=0)
add_executable(tracex_test tests/tracex_test.cpp)
target_link_libraries(tracex_test PRIVATE rtos_options)
rtos_host_warnings(tracex_test)
add_test(NAME tracex_viewer COMMAND tracex_test "${CMAKE_BINARY_DIR}/tracex_sample.trx")
set_tests_properties(tracex_viewer PROPERTIES FIXTURES_SETUP tracex_sample TIMEOUT 20)
add_test(NAME tracex_tool_roundtrip
  COMMAND ${rtos_tools_COMMAND} tracex-inspect
    --in "${CMAKE_BINARY_DIR}/tracex_sample.trx"
    --html "${CMAKE_BINARY_DIR}/tracex_viewer.html")
set_tests_properties(tracex_tool_roundtrip PROPERTIES FIXTURES_REQUIRED tracex_sample TIMEOUT 20)
if(TARGET nexrt_nx_crypto)
  add_executable(tx_nx_crypto_test tests/threadx_nx_crypto_test.cpp)
  target_link_libraries(tx_nx_crypto_test PRIVATE nexrt::nx_crypto)
  rtos_host_warnings(tx_nx_crypto_test)
  add_test(NAME tx_nx_crypto COMMAND tx_nx_crypto_test)
  set_tests_properties(tx_nx_crypto PROPERTIES TIMEOUT 20)
endif()
if(TARGET nexrt_filex)
  add_executable(tx_filex_test tests/threadx_filex_test.cpp)
  target_link_libraries(tx_filex_test PRIVATE nexrt::filex)
  rtos_host_warnings(tx_filex_test)
  add_test(NAME tx_filex COMMAND tx_filex_test)
  set_tests_properties(tx_filex PROPERTIES TIMEOUT 20)
endif()
if(TARGET nexrt_usbx)
  add_executable(tx_usbx_test tests/threadx_usbx_test.cpp)
  target_link_libraries(tx_usbx_test PRIVATE nexrt::usbx)
  rtos_host_warnings(tx_usbx_test)
  add_test(NAME tx_usbx COMMAND tx_usbx_test)
  set_tests_properties(tx_usbx PROPERTIES TIMEOUT 20)
endif()
if(TARGET nexrt_netxduo AND TARGET rtos_ethernet)
  add_executable(tx_netxduo_test tests/threadx_netxduo_test.cpp)
  target_link_libraries(tx_netxduo_test PRIVATE nexrt::netxduo rtos_ethernet)
  rtos_host_warnings(tx_netxduo_test)
  add_test(NAME tx_netxduo COMMAND tx_netxduo_test)
  set_tests_properties(tx_netxduo PROPERTIES TIMEOUT 30)
endif()
if(TARGET nexrt_posix_fs AND TARGET nexrt_netxduo_bsd AND TARGET rtos_ethernet)
  add_executable(posix_fs_bsd_test tests/posix_fs_bsd_test.cpp)
  target_link_libraries(posix_fs_bsd_test PRIVATE nexrt::posix_fs nexrt::filex nexrt::netxduo_bsd nexrt::netxduo rtos_ethernet)
  rtos_host_warnings(posix_fs_bsd_test)
  add_test(NAME posix_fs_bsd COMMAND posix_fs_bsd_test)
  set_tests_properties(posix_fs_bsd PROPERTIES TIMEOUT 30)
endif()
rtos_host_test(rtos_gaps_test NAME rtos_gaps SYNC SOURCES tests/rtos_gaps.cpp LIBRARIES rtos_sync_model)
rtos_host_test(tier1_flight_test NAME tier1_flight SYNC SOURCES tests/tier1_flight.cpp LIBRARIES rtos_sync_model)
rtos_host_test(tier2_monitor_test NAME tier2_monitor SOURCES tests/tier2_monitor.cpp src/monitor.cpp LIBRARIES rtos_options)
find_package(Threads REQUIRED)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  # Exercise the same freestanding atomic builtins as both virt ports.
  rtos_host_test(dual_gate_test NAME dual_gate SOURCES tests/dual_gate.cpp LIBRARIES Threads::Threads)
  set_tests_properties(dual_gate PROPERTIES TIMEOUT 20)
endif()
if(RTOS_ETHERNET)
  rtos_host_test(io_services_test NAME io_services SOURCES tests/io_services.cpp src/storage.cpp
                 LIBRARIES rtos_ethernet Threads::Threads)
endif()
rtos_host_test(amp_restart_test NAME amp_restart SOURCES tests/amp_restart.cpp LIBRARIES Threads::Threads)
rtos_host_test(elf_loader_amp_test NAME elf_loader_amp SOURCES tests/elf_loader_amp.cpp src/elf_loader.cpp LIBRARIES rtos_options)
rtos_host_test(storage_test NAME storage SOURCES tests/storage.cpp src/storage.cpp LIBRARIES rtos_options)
rtos_host_test(storage_fuzz_test NAME storage_fuzz SOURCES tests/storage_fuzz.cpp src/storage.cpp LIBRARIES rtos_options)
rtos_host_test(flash_emulators_test NAME flash_emulators SOURCES tests/flash_emulators.cpp src/storage.cpp LIBRARIES rtos_options)
rtos_host_test(nand_lifecycle_sim_test NAME nand_lifecycle_sim SOURCES tests/nand_lifecycle_sim.cpp src/storage.cpp LIBRARIES rtos_options)

# Sandboxed diagnostic scripting VM + C# NexRT.Script compiler end-to-end test.
add_executable(script_vm_test tests/script_vm.cpp src/script_vm.cpp)
target_include_directories(script_vm_test PRIVATE include src tests)
target_link_libraries(script_vm_test PRIVATE rtos_options)
rtos_host_warnings(script_vm_test)
if(DOTNET_EXECUTABLE)
  add_test(NAME script_compiler COMMAND ${script_tool_COMMAND} self-test)
  set_tests_properties(script_compiler PROPERTIES TIMEOUT 30)
  add_test(NAME mutate_tool COMMAND ${mutate_tool_COMMAND} self-test)
  set_tests_properties(mutate_tool PROPERTIES TIMEOUT 30)
  add_test(NAME mutate_anchors COMMAND ${mutate_tool_COMMAND} check "${CMAKE_SOURCE_DIR}")
  set_tests_properties(mutate_anchors PROPERTIES TIMEOUT 30)
  set(nxr_bus_health_nxs "${CMAKE_BINARY_DIR}/bus_health.nxs")
  add_custom_command(
    OUTPUT "${nxr_bus_health_nxs}"
    COMMAND ${script_tool_COMMAND} compile
      "${CMAKE_SOURCE_DIR}/tests/scripts/bus_health.nxs.src"
      "${nxr_bus_health_nxs}" --fuel 512
    DEPENDS script_tool "${script_tool_OUTPUT}" "${CMAKE_SOURCE_DIR}/tests/scripts/bus_health.nxs.src"
    VERBATIM)
  add_custom_target(bus_health_script ALL DEPENDS "${nxr_bus_health_nxs}")
  add_test(NAME script_vm_e2e COMMAND script_vm_test "${nxr_bus_health_nxs}")
  set_tests_properties(script_vm_e2e PROPERTIES TIMEOUT 120)
  rtos_memcheck(script_vm_test script_vm_e2e "${nxr_bus_health_nxs}")
else()
  add_test(NAME script_vm COMMAND script_vm_test)
  set_tests_properties(script_vm PROPERTIES TIMEOUT 120)
  rtos_memcheck(script_vm_test script_vm)
endif()

# Cameo.Embed static C++20 VM + NexRT AXI/pointer/monitor/storage/watchpoint/debug integration test.
add_executable(cameo_embed_test tests/cameo_embed.cpp src/monitor.cpp src/storage.cpp)
target_include_directories(cameo_embed_test PRIVATE include src tests)
target_compile_definitions(cameo_embed_test PRIVATE RTOS_TRACE=1 RTOS_MONITOR=1 RTOS_STORAGE=1 RTOS_HW_SCHED=1 RTOS_CAMEO_EMBED=1)
rtos_host_warnings(cameo_embed_test)
add_test(NAME cameo_embed COMMAND cameo_embed_test)
set_tests_properties(cameo_embed PROPERTIES TIMEOUT 120)
rtos_memcheck(cameo_embed_test cameo_embed)

# CRC-aware binary, bytecode, and UART stream fuzzers (ELF32, Cameo.Embed, Script VM, Monitor).
add_executable(parsers_fuzz_test tests/parsers_fuzz.cpp src/elf_loader.cpp src/script_vm.cpp src/monitor.cpp)
target_include_directories(parsers_fuzz_test PRIVATE include src tests)
target_compile_definitions(parsers_fuzz_test PRIVATE RTOS_TRACE=1 RTOS_MONITOR=1 RTOS_CAMEO_EMBED=1)
rtos_host_warnings(parsers_fuzz_test)
add_test(NAME parsers_fuzz COMMAND parsers_fuzz_test)
set_tests_properties(parsers_fuzz PROPERTIES TIMEOUT 120)
rtos_memcheck(parsers_fuzz_test parsers_fuzz)

# ISO C++26 language & freestanding library feature verification suite.
add_executable(cpp26_features_test tests/cpp26_features.cpp src/storage.cpp)
target_include_directories(cpp26_features_test PRIVATE include src tests)
target_compile_definitions(cpp26_features_test PRIVATE RTOS_SYNC=1 RTOS_STORAGE=1)
target_link_libraries(cpp26_features_test PRIVATE rtos_sync_model)
rtos_host_warnings(cpp26_features_test)
add_test(NAME cpp26_features COMMAND cpp26_features_test)
set_tests_properties(cpp26_features PROPERTIES TIMEOUT 60)
rtos_memcheck(cpp26_features_test cpp26_features)

find_program(NXR_DAFNY_EXECUTABLE NAMES dafny HINTS "$ENV{HOME}/.dotnet/tools")
find_program(NXR_Z3_EXECUTABLE NAMES z3)
if(NXR_DAFNY_EXECUTABLE AND NXR_Z3_EXECUTABLE AND NOT RTOS_HOST_SANITIZERS AND NOT RTOS_HOST_VALGRIND)
  foreach(dfy_name IN ITEMS SchedulerProof LockFreedomProof DmaOwnershipProof TmrVoterProof StorageProof PoolProof ScriptVmProof CameoEmbedProof)
    add_test(NAME dafny_${dfy_name}
      COMMAND ${NXR_DAFNY_EXECUTABLE} verify --solver-path ${NXR_Z3_EXECUTABLE}
              "${CMAKE_SOURCE_DIR}/formal/${dfy_name}.dfy")
    set_tests_properties(dafny_${dfy_name} PROPERTIES TIMEOUT 120)
  endforeach()
endif()

find_program(NXR_VERILATOR_EXECUTABLE NAMES verilator)
if(NXR_VERILATOR_EXECUTABLE AND NOT RTOS_HOST_SANITIZERS AND NOT RTOS_HOST_VALGRIND)
  set(nxr_v_makeflags "CXX=${CMAKE_CXX_COMPILER} LINK=${CMAKE_CXX_COMPILER}")
  set(nxr_v_sched_dir "${CMAKE_BINARY_DIR}/verilator_hw_sched")
  set(nxr_v_sched_bin "${nxr_v_sched_dir}/Vnexrt_hw_sched")
  add_custom_command(
    OUTPUT "${nxr_v_sched_bin}"
    COMMAND ${NXR_VERILATOR_EXECUTABLE} -Wall --cc --exe --build -j 0
      --Mdir "${nxr_v_sched_dir}"
      -MAKEFLAGS "${nxr_v_makeflags}"
      -CFLAGS "-std=c++${RTOS_CXX_STANDARD} -O2 -I${CMAKE_SOURCE_DIR}/include -I${CMAKE_SOURCE_DIR}/src -UNDEBUG"
      "${CMAKE_SOURCE_DIR}/rtl/nexrt_hw_sched.sv"
      "${CMAKE_SOURCE_DIR}/tests/hw_sched_verilator.cpp"
    DEPENDS "${CMAKE_SOURCE_DIR}/rtl/nexrt_hw_sched.sv"
            "${CMAKE_SOURCE_DIR}/tests/hw_sched_verilator.cpp"
            "${CMAKE_SOURCE_DIR}/include/rtos_hw_sched.hpp"
            "${CMAKE_SOURCE_DIR}/include/rtos_cpp26.hpp"
    VERBATIM)
  add_custom_target(hw_sched_verilator_sim ALL DEPENDS "${nxr_v_sched_bin}")
  add_test(NAME hw_sched_verilator COMMAND "${nxr_v_sched_bin}")
  set_tests_properties(hw_sched_verilator PROPERTIES TIMEOUT 120)

  set(nxr_v_rf_dir "${CMAKE_BINARY_DIR}/verilator_banked_rf")
  set(nxr_v_rf_bin "${nxr_v_rf_dir}/Vriscue_banked_rf")
  add_custom_command(
    OUTPUT "${nxr_v_rf_bin}"
    COMMAND ${NXR_VERILATOR_EXECUTABLE} -Wall --cc --exe --build -j 0
      --Mdir "${nxr_v_rf_dir}"
      -MAKEFLAGS "${nxr_v_makeflags}"
      -CFLAGS "-std=c++${RTOS_CXX_STANDARD} -O2 -UNDEBUG"
      "${CMAKE_SOURCE_DIR}/rtl/riscue_banked_rf.sv"
      "${CMAKE_SOURCE_DIR}/tests/banked_rf_verilator.cpp"
    DEPENDS "${CMAKE_SOURCE_DIR}/rtl/riscue_banked_rf.sv"
            "${CMAKE_SOURCE_DIR}/tests/banked_rf_verilator.cpp"
    VERBATIM)
  add_custom_target(banked_rf_verilator_sim ALL DEPENDS "${nxr_v_rf_bin}")
  add_test(NAME banked_rf_verilator COMMAND "${nxr_v_rf_bin}")
  set_tests_properties(banked_rf_verilator PROPERTIES TIMEOUT 120)

  set(nxr_v_flash_dir "${CMAKE_BINARY_DIR}/verilator_flash_axi")
  set(nxr_v_flash_bin "${nxr_v_flash_dir}/Vnexrt_flash_subsys_axi")
  add_custom_command(
    OUTPUT "${nxr_v_flash_bin}"
    COMMAND ${NXR_VERILATOR_EXECUTABLE} -Wall --cc --exe --build -j 0
      --Mdir "${nxr_v_flash_dir}"
      --top-module nexrt_flash_subsys_axi
      -MAKEFLAGS "${nxr_v_makeflags}"
      -CFLAGS "-std=c++${RTOS_CXX_STANDARD} -O2 -I${CMAKE_SOURCE_DIR}/include -I${CMAKE_SOURCE_DIR}/src -UNDEBUG"
      "${CMAKE_SOURCE_DIR}/rtl/nexrt_axi_lite_slave.sv"
      "${CMAKE_SOURCE_DIR}/rtl/nexrt_spi_flash_axi.sv"
      "${CMAKE_SOURCE_DIR}/rtl/nexrt_onfi_nand_axi.sv"
      "${CMAKE_SOURCE_DIR}/rtl/nexrt_cfi_nor_axi.sv"
      "${CMAKE_SOURCE_DIR}/rtl/nexrt_flash_subsys_axi.sv"
      "${CMAKE_SOURCE_DIR}/tests/flash_axi_verilator.cpp"
      "${CMAKE_SOURCE_DIR}/src/storage.cpp"
    DEPENDS "${CMAKE_SOURCE_DIR}/rtl/nexrt_axi_lite_slave.sv"
            "${CMAKE_SOURCE_DIR}/rtl/nexrt_spi_flash_axi.sv"
            "${CMAKE_SOURCE_DIR}/rtl/nexrt_onfi_nand_axi.sv"
            "${CMAKE_SOURCE_DIR}/rtl/nexrt_cfi_nor_axi.sv"
            "${CMAKE_SOURCE_DIR}/rtl/nexrt_flash_subsys_axi.sv"
            "${CMAKE_SOURCE_DIR}/tests/flash_axi_verilator.cpp"
            "${CMAKE_SOURCE_DIR}/src/storage.cpp"
            "${CMAKE_SOURCE_DIR}/include/rtos_cpp26.hpp"
            "${CMAKE_SOURCE_DIR}/include/rtos_storage.hpp"
            "${CMAKE_SOURCE_DIR}/include/rtos_storage_axi.hpp"
            "${CMAKE_SOURCE_DIR}/include/rtos_flash_mocks.hpp"
    VERBATIM)
  add_custom_target(flash_axi_verilator_sim ALL DEPENDS "${nxr_v_flash_bin}")
  add_test(NAME flash_axi_verilator COMMAND "${nxr_v_flash_bin}")
  set_tests_properties(flash_axi_verilator PROPERTIES TIMEOUT 120)

  set(nxr_v_z80_dir "${CMAKE_BINARY_DIR}/verilator_z80_tang20k")
  set(nxr_v_z80_bin "${nxr_v_z80_dir}/z80_tang20k_verilator")
  set(nxr_v_z80_rtl "${CMAKE_SOURCE_DIR}/rtl/z80_tang20k")
  add_custom_command(
    OUTPUT "${nxr_v_z80_bin}"
    COMMAND ${NXR_VERILATOR_EXECUTABLE} -Wall --cc --exe --build -j 0
      --Mdir "${nxr_v_z80_dir}"
      --top-module tang20k_z80_top
      -o z80_tang20k_verilator
      -GPOR_CYCLES=16
      -GDEBOUNCE_CYCLES=8
      -MAKEFLAGS "${nxr_v_makeflags}"
      -CFLAGS "-std=c++${RTOS_CXX_STANDARD} -O2 -UNDEBUG"
      "${nxr_v_z80_rtl}/tv80.vlt"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_alu.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_mcode.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_reg.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_core.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80s.v"
      "${nxr_v_z80_rtl}/nexrt_z80_rom.sv"
      "${nxr_v_z80_rtl}/nexrt_z80_ram.sv"
      "${nxr_v_z80_rtl}/nexrt_z80_uart.sv"
      "${nxr_v_z80_rtl}/nexrt_z80_soc.sv"
      "${nxr_v_z80_rtl}/tang20k_z80_top.sv"
      "${CMAKE_SOURCE_DIR}/tests/z80_tang20k_verilator.cpp"
    DEPENDS "${nxr_v_z80_rtl}/tv80.vlt"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_alu.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_mcode.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_reg.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_core.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80s.v"
            "${nxr_v_z80_rtl}/nexrt_z80_rom.sv"
            "${nxr_v_z80_rtl}/nexrt_z80_ram.sv"
            "${nxr_v_z80_rtl}/nexrt_z80_uart.sv"
            "${nxr_v_z80_rtl}/nexrt_z80_soc.sv"
            "${nxr_v_z80_rtl}/tang20k_z80_top.sv"
            "${CMAKE_SOURCE_DIR}/tests/z80_tang20k_verilator.cpp"
    VERBATIM)
  add_custom_target(z80_tang20k_verilator_sim ALL DEPENDS "${nxr_v_z80_bin}")
  add_test(NAME z80_tang20k_verilator COMMAND "${nxr_v_z80_bin}" --self-test)
  set_tests_properties(z80_tang20k_verilator PROPERTIES TIMEOUT 120)

  set(nxr_v_zp20k_dir "${CMAKE_BINARY_DIR}/verilator_z80_tang_primer_20k")
  set(nxr_v_zp20k_bin "${nxr_v_zp20k_dir}/z80_tang_primer_20k_verilator")
  add_custom_command(
    OUTPUT "${nxr_v_zp20k_bin}"
    COMMAND ${NXR_VERILATOR_EXECUTABLE} -Wall --cc --exe --build -j 0
      --Mdir "${nxr_v_zp20k_dir}"
      --top-module tang_primer_20k_z80_top
      --prefix Vtang20k_z80_top
      -o z80_tang_primer_20k_verilator
      -GPOR_CYCLES=16
      -GDEBOUNCE_CYCLES=8
      -MAKEFLAGS "${nxr_v_makeflags}"
      -CFLAGS "-std=c++${RTOS_CXX_STANDARD} -O2 -UNDEBUG"
      "${nxr_v_z80_rtl}/tv80.vlt"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_alu.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_mcode.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_reg.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80_core.v"
      "${nxr_v_z80_rtl}/third_party/tv80/tv80s.v"
      "${nxr_v_z80_rtl}/nexrt_z80_rom.sv"
      "${nxr_v_z80_rtl}/nexrt_z80_ram.sv"
      "${nxr_v_z80_rtl}/nexrt_z80_uart.sv"
      "${nxr_v_z80_rtl}/nexrt_z80_soc.sv"
      "${nxr_v_z80_rtl}/tang20k_z80_top.sv"
      "${nxr_v_z80_rtl}/tang_primer_20k_z80_top.sv"
      "${CMAKE_SOURCE_DIR}/tests/z80_tang20k_verilator.cpp"
    DEPENDS "${nxr_v_z80_rtl}/tv80.vlt"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_alu.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_mcode.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_reg.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80_core.v"
            "${nxr_v_z80_rtl}/third_party/tv80/tv80s.v"
            "${nxr_v_z80_rtl}/nexrt_z80_rom.sv"
            "${nxr_v_z80_rtl}/nexrt_z80_ram.sv"
            "${nxr_v_z80_rtl}/nexrt_z80_uart.sv"
            "${nxr_v_z80_rtl}/nexrt_z80_soc.sv"
            "${nxr_v_z80_rtl}/tang20k_z80_top.sv"
            "${nxr_v_z80_rtl}/tang_primer_20k_z80_top.sv"
            "${CMAKE_SOURCE_DIR}/tests/z80_tang20k_verilator.cpp"
    VERBATIM)
  add_custom_target(z80_tang_primer_20k_verilator_sim ALL DEPENDS "${nxr_v_zp20k_bin}")
  add_test(NAME z80_tang_primer_20k_verilator COMMAND "${nxr_v_zp20k_bin}" --self-test --active-low)
  set_tests_properties(z80_tang_primer_20k_verilator PROPERTIES TIMEOUT 120)

  if(DOTNET_EXECUTABLE)
    add_test(NAME flagship_evidence
      COMMAND ${flagship_tool_COMMAND} verify "${nxr_v_sched_bin}" "${nxr_v_rf_bin}"
              "${CMAKE_BINARY_DIR}/flagship-evidence.json")
    set_tests_properties(flagship_evidence PROPERTIES TIMEOUT 120)
  endif()

  if(NXR_DAFNY_EXECUTABLE AND NXR_Z3_EXECUTABLE AND DOTNET_EXECUTABLE)
    file(GLOB_RECURSE NXR_DAFNY_RUNTIME_DLLS
      "$ENV{HOME}/.dotnet/tools/.store/dafny/*/DafnyRuntime.dll")
    if(NXR_DAFNY_RUNTIME_DLLS)
      list(GET NXR_DAFNY_RUNTIME_DLLS 0 NXR_DAFNY_RUNTIME_DLL)
      set(nxr_dfy_cs_dir "${CMAKE_BINARY_DIR}/dafny_cs")
      set(nxr_dfy_cs_file "${nxr_dfy_cs_dir}/SchedulerProof.cs")
      set(nxr_formal_oracle_out "${CMAKE_BINARY_DIR}/formal-oracle")
      set(nxr_formal_oracle_dll "${nxr_formal_oracle_out}/NexRT.FormalOracle.dll")
      add_custom_command(
        OUTPUT "${nxr_dfy_cs_file}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${nxr_dfy_cs_dir}"
        COMMAND ${NXR_DAFNY_EXECUTABLE} translate cs
          --solver-path "${NXR_Z3_EXECUTABLE}"
          --output "${nxr_dfy_cs_dir}/SchedulerProof"
          "${CMAKE_SOURCE_DIR}/formal/SchedulerProof.dfy"
        DEPENDS "${CMAKE_SOURCE_DIR}/formal/SchedulerProof.dfy"
        VERBATIM)
      add_custom_command(
        OUTPUT "${nxr_formal_oracle_dll}"
        COMMAND ${DOTNET_EXECUTABLE} build
          "${CMAKE_SOURCE_DIR}/tools/NexRT.FormalOracle/NexRT.FormalOracle.csproj"
          --configuration Release --nologo
          --output "${nxr_formal_oracle_out}"
          "-p:BaseIntermediateOutputPath=${CMAKE_BINARY_DIR}/formal-oracle-obj/"
          "-p:GeneratedDafnyCs=${nxr_dfy_cs_file}"
          "-p:DafnyRuntimeDll=${NXR_DAFNY_RUNTIME_DLL}"
        DEPENDS "${nxr_dfy_cs_file}"
                "${CMAKE_SOURCE_DIR}/tools/NexRT.FormalOracle/Program.cs"
                "${CMAKE_SOURCE_DIR}/tools/NexRT.FormalOracle/NexRT.FormalOracle.csproj"
                "${CMAKE_SOURCE_DIR}/tools/HostProcess.cs"
        VERBATIM)
      add_custom_target(formal_oracle_tool ALL DEPENDS "${nxr_formal_oracle_dll}")
      add_test(NAME dafny_rtl_lockstep
        COMMAND ${DOTNET_EXECUTABLE} "${nxr_formal_oracle_dll}" "${nxr_v_sched_bin}")
      set_tests_properties(dafny_rtl_lockstep PROPERTIES TIMEOUT 120)
    endif()
  endif()
endif()

# Deliberately invalid probes are never ordinary tests or firmware dependencies.
if(RTOS_HOST_SANITIZERS OR RTOS_HOST_VALGRIND)
  add_executable(memory_negative_probe tests/memory_negative.cpp)
  rtos_host_warnings(memory_negative_probe)
  if(RTOS_HOST_SANITIZERS)
    foreach(mode IN ITEMS asan ubsan)
      add_test(NAME negative_${mode} COMMAND ${evidence_tool_COMMAND} probe ${mode}
        $<TARGET_FILE:memory_negative_probe> ${CMAKE_BINARY_DIR}/negative-${mode}.log)
      set_tests_properties(negative_${mode} PROPERTIES TIMEOUT 40)
    endforeach()
  else()
    add_test(NAME negative_valgrind COMMAND ${evidence_tool_COMMAND} probe valgrind
      $<TARGET_FILE:memory_negative_probe> ${CMAKE_BINARY_DIR}/negative-valgrind.log
      ${NXR_VALGRIND_EXECUTABLE} "${NXR_VALGRIND_LIB}")
    set_tests_properties(negative_valgrind PROPERTIES TIMEOUT 40 LABELS memcheck)
  endif()
endif()

if(RTOS_HOST_COVERAGE AND DOTNET_EXECUTABLE)
  set(RTOS_COVERAGE_MIN_LINE "88" CACHE STRING "Minimum line coverage percentage for coverage_check")
  set(RTOS_COVERAGE_MIN_BRANCH "64" CACHE STRING "Minimum branch coverage percentage for coverage_check")
  add_custom_target(coverage_check
    COMMAND ${rtos_tools_COMMAND} coverage
      --build-dir "${CMAKE_BINARY_DIR}"
      --source-root "${CMAKE_SOURCE_DIR}"
      --targets "src/kernel.cpp,src/sync.cpp,src/mutex.cpp"
      --min-line "${RTOS_COVERAGE_MIN_LINE}"
      --min-branch "${RTOS_COVERAGE_MIN_BRANCH}"
      --out "${CMAKE_BINARY_DIR}/coverage-report.txt"
    DEPENDS rtos_tools
    VERBATIM)
endif()
