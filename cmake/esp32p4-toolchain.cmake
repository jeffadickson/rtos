set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT DEFINED ESP32P4_TOOLCHAIN_PREFIX)
  find_program(_esp32p4_gcc NAMES riscv32-esp-elf-gcc riscv64-unknown-elf-gcc)
  if(_esp32p4_gcc MATCHES "riscv32-esp-elf-gcc$")
    string(REGEX REPLACE "gcc$" "" ESP32P4_TOOLCHAIN_PREFIX "${_esp32p4_gcc}")
  elseif(_esp32p4_gcc)
    string(REGEX REPLACE "gcc$" "" ESP32P4_TOOLCHAIN_PREFIX "${_esp32p4_gcc}")
  else()
    set(ESP32P4_TOOLCHAIN_PREFIX "riscv64-unknown-elf-")
  endif()
endif()

set(CMAKE_C_COMPILER   "${ESP32P4_TOOLCHAIN_PREFIX}gcc")
set(CMAKE_CXX_COMPILER "${ESP32P4_TOOLCHAIN_PREFIX}g++")
set(CMAKE_ASM_COMPILER "${ESP32P4_TOOLCHAIN_PREFIX}gcc")
set(CMAKE_AR           "${ESP32P4_TOOLCHAIN_PREFIX}ar" CACHE FILEPATH "ar")
set(CMAKE_NM           "${ESP32P4_TOOLCHAIN_PREFIX}nm" CACHE FILEPATH "nm")
set(CMAKE_OBJCOPY      "${ESP32P4_TOOLCHAIN_PREFIX}objcopy" CACHE FILEPATH "objcopy")
set(CMAKE_OBJDUMP      "${ESP32P4_TOOLCHAIN_PREFIX}objdump" CACHE FILEPATH "objdump")
set(CMAKE_SIZE         "${ESP32P4_TOOLCHAIN_PREFIX}size" CACHE FILEPATH "size")

set(ESP32P4_RV32_FLAGS "-march=rv32imac_zicsr -mabi=ilp32 -mcmodel=medlow -mno-relax -msmall-data-limit=0 -ffreestanding -fno-builtin -fno-pic -fno-stack-protector")
set(CMAKE_C_FLAGS_INIT   "${ESP32P4_RV32_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${ESP32P4_RV32_FLAGS} -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-unwind-tables -fno-asynchronous-unwind-tables")
set(CMAKE_ASM_FLAGS_INIT "${ESP32P4_RV32_FLAGS}")

if(NOT DEFINED RTOS_LIBGCC)
  execute_process(
    COMMAND "${CMAKE_C_COMPILER}" -march=rv32imac_zicsr -mabi=ilp32 -print-libgcc-file-name
    OUTPUT_VARIABLE _nxr_p4_libgcc
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(_nxr_p4_libgcc AND EXISTS "${_nxr_p4_libgcc}")
    set(RTOS_LIBGCC "${_nxr_p4_libgcc}" CACHE FILEPATH "RV32IMAC libgcc archive")
  else()
    set(RTOS_LIBGCC gcc CACHE FILEPATH "RV32IMAC libgcc archive")
  endif()
endif()
