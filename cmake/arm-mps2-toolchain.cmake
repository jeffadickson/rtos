set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR cortex-m3)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER "clang-20")
set(CMAKE_CXX_COMPILER "clang++-20")
set(CMAKE_ASM_COMPILER "clang-20")
set(CMAKE_NM "llvm-nm-20" CACHE FILEPATH "nm")
set(CMAKE_SIZE "llvm-size-20" CACHE FILEPATH "size")

set(ARM_M3_FLAGS "--target=thumbv7m-none-eabi -mcpu=cortex-m3 -mthumb -mfloat-abi=soft")
set(CMAKE_C_FLAGS_INIT "${ARM_M3_FLAGS} -ffreestanding -fno-builtin")
set(CMAKE_CXX_FLAGS_INIT "${ARM_M3_FLAGS} -std=c++26 -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-unwind-tables -fno-asynchronous-unwind-tables")
set(CMAKE_ASM_FLAGS_INIT "${ARM_M3_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${ARM_M3_FLAGS} -fuse-ld=lld-20")

if(NOT DEFINED RTOS_LIBGCC)
  execute_process(
    COMMAND arm-none-eabi-gcc -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -print-libgcc-file-name
    OUTPUT_VARIABLE _nxr_arm_libgcc
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(_nxr_arm_libgcc AND EXISTS "${_nxr_arm_libgcc}")
    set(RTOS_LIBGCC "${_nxr_arm_libgcc}" CACHE FILEPATH "Cortex-M3 libgcc archive")
  else()
    set(RTOS_LIBGCC "" CACHE FILEPATH "Cortex-M3 libgcc archive")
  endif()
endif()
