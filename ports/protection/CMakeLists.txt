# Standalone, fixed-profile integration witnesses for the two exception ABIs.
if(RTOS_CLIC_BASE OR RTOS_FLIGHT_BUILD OR RTOS_HW_SCHED OR RTOS_SMP)
  message(FATAL_ERROR "Protection tests require single-core software scheduling, non-flight")
endif()
find_program(CLANG NAMES clang++-20 clang++-19 clang++ REQUIRED)
if(NOT RTOS_CXX_STANDARD OR RTOS_CXX_STANDARD STREQUAL "AUTO")
  set(RTOS_CXX_STANDARD 20)
endif()
find_program(LLD NAMES ld.lld-20 ld.lld-19 ld.lld REQUIRED)
find_program(QEMU_ARM qemu-system-arm REQUIRED)
find_program(QEMU_RV qemu-system-riscv32 REQUIRED)
find_program(RV_GCC riscv64-unknown-elf-gcc REQUIRED)
execute_process(COMMAND ${RV_GCC} -march=rv32im -mabi=ilp32 -print-libgcc-file-name
  OUTPUT_VARIABLE RV_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
if(NOT ARM_LIBGCC)
  find_program(ARM_GCC arm-none-eabi-gcc REQUIRED)
  execute_process(COMMAND ${ARM_GCC} -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -print-libgcc-file-name
    OUTPUT_VARIABLE ARM_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
endif()
file(GLOB headers CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/include/*.hpp ${PROJECT_SOURCE_DIR}/include/rtos/detail/*.hpp ${PROJECT_SOURCE_DIR}/src/*.hpp)
function(witness arch port runtime)
  if(NOT EXISTS "${runtime}")
    message(FATAL_ERROR "Missing ${arch} libgcc archive")
  endif()
  set(image ${CMAKE_CURRENT_BINARY_DIR}/guard-${arch}.elf)
  set(dir ports/${port})
  set(src ${dir}/start.S ${dir}/context.S src/kernel.cpp src/memory.cpp src/sync.cpp
          src/mutex.cpp examples/protection.cpp)
  if(arch STREQUAL "arm")
    list(APPEND src ${dir}/fault.cpp)
    set(target --target=arm-none-eabi -mcpu=cortex-m3 -mthumb -mfloat-abi=soft)
    set(sim ${QEMU_ARM} -M mps2-an385 -serial none -semihosting -icount shift=3,align=off,sleep=off)
  else()
    set(target -DRTOS_IRQ_LINES=32 --target=riscv32-none-elf -march=rv32im_zicsr -mabi=ilp32 -mno-relax -Wl,--defsym=__virt_ram=1)
    set(sim ${QEMU_RV} -M virt -bios none -nic none -serial stdio)
  endif()
  list(TRANSFORM src PREPEND "${PROJECT_SOURCE_DIR}/")
  file(GLOB port_headers CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/${dir}/*.hpp)
  add_custom_command(OUTPUT ${image}
    COMMAND ${CLANG} -std=c++${RTOS_CXX_STANDARD} -O2 -g -Wall -Wextra -Werror -ffreestanding -nostdlib
      -fno-rtti -fno-exceptions -fdata-sections -ffunction-sections --ld-path=${LLD} -Wl,--gc-sections
      -Iinclude -Isrc -I${dir} -DRTOS_HW_PROTECT=1 -DRTOS_USER_MODE=1 -DRTOS_THREAD_POOL=1
      -DRTOS_POLL=1 -DRTOS_SYNC=1 -DRTOS_STACK_WATERMARK=1 -DRTOS_NOTIFY_SLOTS=4 -DRTOS_MAX_THREADS=8
      ${target} -Wl,-T,${dir}/link.ld ${src} ${runtime} -o ${image}
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    DEPENDS ${src} ${headers} ${port_headers} ${PROJECT_SOURCE_DIR}/${dir}/link.ld ${runtime} VERBATIM)
  add_custom_target(guard-${arch} ALL DEPENDS ${image})
  add_test(NAME protection_${arch} COMMAND ${sim} -display none -monitor none -kernel ${image})
  set_tests_properties(protection_${arch} PROPERTIES TIMEOUT 10
    PASS_REGULAR_EXPRESSION "PROTECTION PASS" FAIL_REGULAR_EXPRESSION "PROTECTION FAIL")
endfunction()
witness(arm arm-mps2 "${ARM_LIBGCC}")
witness(rv riscue "${RV_LIBGCC}")
