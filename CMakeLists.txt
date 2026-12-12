cmake_minimum_required(VERSION 3.22)
# Standalone dual-core simulation uses Clang for both architectures. Keep
# single-board catalogue validation and toolchains independent of this matrix.
if(RTOS_TARGET_ID STREQUAL "qemu-virt-dual")
  project(nexrt_dual NONE)
  enable_testing()
  add_subdirectory(ports/multicore)
  return()
endif()
include(cmake/platform.cmake)
project(riscue_rtos VERSION 0.2.0 LANGUAGES C CXX ASM)
include(CheckCXXCompilerFlag)
check_cxx_compiler_flag("-std=c++26" NEXRT_COMPILER_SUPPORTS_CXX26)
if(NOT NEXRT_COMPILER_SUPPORTS_CXX26)
  message(FATAL_ERROR "NexRT requires a C++26-capable compiler supporting -std=c++26 (e.g. clang++-20 or g++-14). Current compiler: ${CMAKE_CXX_COMPILER} (${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION})")
endif()
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-std=c++26>)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(cmake/configuration.cmake)
include(cmake/host-memory.cmake)
include(cmake/host-tools.cmake)
nexrt_add_host_tool(rtos_tools Rtos.Tools tools/Rtos.Tools/Rtos.Tools.csproj)
nexrt_add_host_tool(evidence_tool NexRT.Evidence tools/NexRT.Evidence/NexRT.Evidence.csproj)
nexrt_add_host_tool(handoff_tool NexRT.Handoff tools/NexRT.Handoff/NexRT.Handoff.csproj)
nexrt_add_host_tool(flagship_tool NexRT.Flagship tools/NexRT.Flagship/NexRT.Flagship.csproj)
nexrt_add_host_tool(script_tool NexRT.Script tools/NexRT.Script/NexRT.Script.csproj)
nexrt_add_host_tool(mutate_tool NexRT.Mutate tools/NexRT.Mutate/NexRT.Mutate.csproj)
add_library(rtos_options INTERFACE)
target_include_directories(rtos_options INTERFACE include src)
add_library(nexrt::options ALIAS rtos_options)
foreach(key MAX_THREADS TICK_HZ IDLE_STACK_BYTES MTIME_ADDRESS MTIMECMP_ADDRESS IPC_MAX_MESSAGE_BYTES MAX_HELD_MUTEXES HWSCHED_BASE RISCUE_BANKS)
  target_compile_definitions(rtos_options INTERFACE RTOS_${key}=${RTOS_${key}})
endforeach()
foreach(key ROUND_ROBIN METRICS STACK_GUARD STACK_WATERMARK SYNC LOGGING DMA STORAGE HW_PROTECT BUDGET_WATCHDOG HW_SCHED RISCUE_BANKED
            FLIGHT_BUILD BOOT RM_PERIOD POOL WORKQUEUE CLOCK_EPOCH TICKLESS TOPIC TRACE MONITOR SCRIPT CAMEO_EMBED ELF_LOADER AMP)
  target_compile_definitions(rtos_options INTERFACE RTOS_${key}=$<BOOL:${RTOS_${key}}>)
endforeach()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(rtos_options INTERFACE -Wall -Wextra -Werror)
endif()
include(cmake/modules.cmake)
if(RTOS_BUILD_FIRMWARE)
  include(cmake/firmware.cmake)
else()
  enable_testing()
  include(cmake/host-tests.cmake)
endif()
find_program(SPHINX_EXECUTABLE NAMES sphinx-build
  HINTS ${CMAKE_SOURCE_DIR}/build/docs-venv/bin ${CMAKE_SOURCE_DIR}/build/docs-venv/Scripts)
if(SPHINX_EXECUTABLE)
  add_custom_target(docs
    COMMAND ${SPHINX_EXECUTABLE} -n -W --keep-going -b html
      ${CMAKE_SOURCE_DIR}/docs ${CMAKE_BINARY_DIR}/docs/html VERBATIM)
else()
  add_custom_target(docs COMMAND ${CMAKE_COMMAND} -E echo
    "Install docs/requirements.txt and reconfigure to locate sphinx-build."
    COMMAND ${CMAKE_COMMAND} -E false VERBATIM)
endif()

include(cmake/requirements.cmake)

include(cmake/static-analysis.cmake)

include(cmake/configure-tool.cmake)

if(RTOS_NATIVE_TOOLS)
  add_custom_target(native_tools DEPENDS rtos_tools evidence_tool handoff_tool flagship_tool script_tool requirements_tool configure_tool)
endif()

nexrt_add_host_tool(workbench_tool NexRT.Workbench tools/NexRT.Workbench/NexRT.Workbench.csproj)

if(RTOS_NATIVE_TOOLS)
  add_dependencies(native_tools workbench_tool)
endif()

option(RTOS_SIMULATION "Build native C# RISCue/SharpTestBench simulation tooling" OFF)
if(RTOS_SIMULATION)
  nexrt_add_host_tool(simulation_tool NexRT.Sim tools/NexRT.Sim/NexRT.Sim.csproj)
  if(RTOS_NATIVE_TOOLS)
    add_dependencies(native_tools simulation_tool)
  endif()
  set(RISCUE_SOURCE_DIR "${CMAKE_SOURCE_DIR}/../RISCue" CACHE PATH "Existing RISCue checkout for simulation")
  set(SHARPTESTBENCH_SOURCE_DIR "${CMAKE_SOURCE_DIR}/../SharpTestBench" CACHE PATH "Existing SharpTestBench checkout")
  set(RTOS_SIM_ELF ${CMAKE_SOURCE_DIR}/build/uart/demo.elf CACHE FILEPATH "Firmware for UART simulation")
  add_custom_target(sharp_demo
    COMMAND ${simulation_tool_COMMAND} ${CMAKE_SOURCE_DIR} ${RISCUE_SOURCE_DIR} ${SHARPTESTBENCH_SOURCE_DIR} ${RTOS_SIM_ELF}
    DEPENDS simulation_tool USES_TERMINAL VERBATIM)
endif()

include(cmake/arm-simulation.cmake)
include(cmake/dependencies.cmake)
