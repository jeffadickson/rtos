set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR cortex-m33)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_COMPILER "arm-none-eabi-gcc")
set(CMAKE_CXX_COMPILER "arm-none-eabi-g++")
set(CMAKE_ASM_COMPILER "arm-none-eabi-gcc")
set(CMAKE_NM "arm-none-eabi-nm" CACHE FILEPATH "nm")
set(CMAKE_SIZE "arm-none-eabi-size" CACHE FILEPATH "size")
set(CMAKE_OBJCOPY "arm-none-eabi-objcopy" CACHE FILEPATH "objcopy")

set(PICO2W_ARCH_FLAGS "-mcpu=cortex-m33 -mthumb -mfloat-abi=soft")
set(CMAKE_C_FLAGS_INIT "${PICO2W_ARCH_FLAGS} -ffreestanding -fno-builtin")
set(CMAKE_CXX_FLAGS_INIT "${PICO2W_ARCH_FLAGS} -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-unwind-tables -fno-asynchronous-unwind-tables")
set(CMAKE_ASM_FLAGS_INIT "${PICO2W_ARCH_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${PICO2W_ARCH_FLAGS}")

if(NOT DEFINED RTOS_LIBGCC)
  execute_process(
    COMMAND arm-none-eabi-gcc -mcpu=cortex-m33 -mthumb -mfloat-abi=soft -print-libgcc-file-name
    OUTPUT_VARIABLE _nxr_pico2w_libgcc
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(_nxr_pico2w_libgcc AND EXISTS "${_nxr_pico2w_libgcc}")
    set(RTOS_LIBGCC "${_nxr_pico2w_libgcc}" CACHE FILEPATH "Cortex-M33 libgcc archive")
  else()
    set(RTOS_LIBGCC "gcc" CACHE FILEPATH "Cortex-M33 libgcc archive")
  endif()
endif()
