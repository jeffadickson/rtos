cmake_minimum_required(VERSION 3.22)
project(MT63Choice NONE)
enable_testing()
find_program(CLANG clang++-19 REQUIRED)
find_program(LLD ld.lld-19 REQUIRED)
find_program(QEMU qemu-system-riscv32 REQUIRED)
get_filename_component(os "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
file(GLOB headers CONFIGURE_DEPENDS "${os}/include/*.hpp" "${os}/src/*.hpp")
foreach(banks 4 8 16 32)
    math(EXPR slots "${banks}-1")
    set(image "${CMAKE_CURRENT_BINARY_DIR}/choice${banks}.elf")
    add_custom_command(OUTPUT "${image}"
        COMMAND "${CLANG}" --target=riscv32-none-elf -march=rv32im_zicsr
            -mabi=ilp32 -mno-relax -std=c++20 -O3 -fvectorize -fslp-vectorize
            -ffreestanding -nostdlib -fno-exceptions -fno-rtti -Wall -Wextra -Werror
            -I${os}/src -I${os}/include -DRTOS_MAX_THREADS=${slots}
            -DRTOS_MT2_BANKS=${banks} -DRTOS_MT3=1 -DRTOS_MT4=1 -DRTOS_MT5=1
            -DRTOS_MT6=1 -DRTOS_MT61=1 -DRTOS_MT62=1 -DRTOS_MT63=1
            --ld-path=${LLD} -Wl,-Ttext=0x80000000,-e,_start
            "${CMAKE_CURRENT_SOURCE_DIR}/choice.cpp" "${os}/src/memory.cpp" -o "${image}"
        DEPENDS choice.cpp "${os}/src/memory.cpp" ${headers} VERBATIM)
    add_custom_target(choice${banks} ALL DEPENDS "${image}")
    add_test(NAME choice_${banks} COMMAND "${QEMU}" -machine virt -nographic
        -bios none -kernel "${image}" -no-reboot)
    set_tests_properties(choice_${banks} PROPERTIES TIMEOUT 60 PASS_REGULAR_EXPRESSION "PASS MT63")
endforeach()
