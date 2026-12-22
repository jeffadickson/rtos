set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR cortex-r5)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_C_COMPILER   "arm-none-eabi-gcc")
set(CMAKE_CXX_COMPILER "arm-none-eabi-g++")
set(CMAKE_ASM_COMPILER "arm-none-eabi-gcc")
set(CMAKE_AR           "arm-none-eabi-ar" CACHE FILEPATH "ar")
set(CMAKE_NM           "arm-none-eabi-nm" CACHE FILEPATH "nm")
set(CMAKE_OBJCOPY      "arm-none-eabi-objcopy" CACHE FILEPATH "objcopy")
set(CMAKE_OBJDUMP      "arm-none-eabi-objdump" CACHE FILEPATH "objdump")
set(CMAKE_SIZE         "arm-none-eabi-size" CACHE FILEPATH "size")

set(HERCULES_FLAGS "-mcpu=cortex-r5 -marm -mfloat-abi=soft")
set(CMAKE_C_FLAGS_INIT   "${HERCULES_FLAGS} -ffreestanding -fno-builtin")
set(CMAKE_CXX_FLAGS_INIT "${HERCULES_FLAGS} -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-unwind-tables -fno-asynchronous-unwind-tables")
set(CMAKE_ASM_FLAGS_INIT "${HERCULES_FLAGS}")

set(RTOS_LIBGCC gcc)
