set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_COMPILER "clang-20")
set(CMAKE_CXX_COMPILER "clang++-20")
set(CMAKE_ASM_COMPILER "clang-20")
set(CMAKE_NM "llvm-nm-20" CACHE FILEPATH "nm")
set(CMAKE_SIZE "llvm-size-20" CACHE FILEPATH "size")

set(RISCV_FLAGS "--target=riscv32-unknown-elf -march=rv32im_zicsr -mabi=ilp32 -mcmodel=medlow -mno-relax -ffreestanding -fno-builtin -fno-pic -fno-stack-protector")
set(CMAKE_C_FLAGS_INIT "${RISCV_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${RISCV_FLAGS} -std=c++26 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit")
set(CMAKE_ASM_FLAGS_INIT "${RISCV_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "--target=riscv32-unknown-elf -fuse-ld=lld-20")

if(NOT DEFINED RTOS_LIBGCC)
  execute_process(
    COMMAND riscv64-unknown-elf-gcc -march=rv32im_zicsr -mabi=ilp32 -print-libgcc-file-name
    OUTPUT_VARIABLE _nxr_rv32_libgcc
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(_nxr_rv32_libgcc AND EXISTS "${_nxr_rv32_libgcc}")
    set(RTOS_LIBGCC "${_nxr_rv32_libgcc}" CACHE FILEPATH "RV32IM libgcc archive")
  else()
    set(RTOS_LIBGCC "" CACHE FILEPATH "RV32IM libgcc archive")
  endif()
endif()
