# Tang Nano 20K Z80 SoC ROM packing, RTL simulation, and OSS CAD Suite bitstream targets.
if(RTOS_TARGET_ID STREQUAL "tang-nano-20k-z80" AND TARGET demo)
  if(NOT TARGET z80_sim_tool)
    nexrt_add_host_tool(z80_sim_tool NexRT.Z80Sim tools/NexRT.Z80Sim/NexRT.Z80Sim.csproj)
  endif()

  set(nxr_t20k_rom_dir "${CMAKE_BINARY_DIR}/rom")
  set(nxr_t20k_rom_lo "${nxr_t20k_rom_dir}/rom_lo.hex")
  set(nxr_t20k_rom_hi "${nxr_t20k_rom_dir}/rom_hi.hex")
  set(nxr_t20k_rom_bin "${nxr_t20k_rom_dir}/rom_48k.bin")

  add_custom_command(
    OUTPUT "${nxr_t20k_rom_lo}" "${nxr_t20k_rom_hi}" "${nxr_t20k_rom_bin}"
    COMMAND ${z80_sim_tool_COMMAND} --pack-rom $<TARGET_FILE:demo> "${nxr_t20k_rom_dir}"
    DEPENDS demo z80_sim_tool
    VERBATIM)
  add_custom_target(tang20k_z80_rom ALL
    DEPENDS "${nxr_t20k_rom_lo}" "${nxr_t20k_rom_hi}" "${nxr_t20k_rom_bin}")

  set(OSS_CAD_SUITE_ROOT "$ENV{OSS_CAD_SUITE_ROOT}" CACHE PATH "Root directory of OSS CAD Suite toolchain")
  set(_nxr_oss_hints "${OSS_CAD_SUITE_ROOT}/bin" "/home/antigravity/toolchains/oss-cad-suite/bin")
  find_program(NXR_YOSYS_EXECUTABLE NAMES yosys HINTS ${_nxr_oss_hints})
  find_program(NXR_NEXTPNR_HIMBAECHEL_EXECUTABLE NAMES nextpnr-himbaechel HINTS ${_nxr_oss_hints})
  find_program(NXR_GOWIN_PACK_EXECUTABLE NAMES gowin_pack HINTS ${_nxr_oss_hints})

  set(_nxr_t20k_rtl_dir "${CMAKE_SOURCE_DIR}/rtl/z80_tang20k")
  set(_nxr_t20k_tv80_files
    "${_nxr_t20k_rtl_dir}/third_party/tv80/tv80_alu.v"
    "${_nxr_t20k_rtl_dir}/third_party/tv80/tv80_mcode.v"
    "${_nxr_t20k_rtl_dir}/third_party/tv80/tv80_reg.v"
    "${_nxr_t20k_rtl_dir}/third_party/tv80/tv80_core.v"
    "${_nxr_t20k_rtl_dir}/third_party/tv80/tv80s.v")
  set(_nxr_t20k_sv_files
    "${_nxr_t20k_rtl_dir}/nexrt_z80_rom.sv"
    "${_nxr_t20k_rtl_dir}/nexrt_z80_ram.sv"
    "${_nxr_t20k_rtl_dir}/nexrt_z80_uart.sv"
    "${_nxr_t20k_rtl_dir}/nexrt_z80_soc.sv"
    "${_nxr_t20k_rtl_dir}/tang20k_z80_top.sv")
  set(_nxr_t20k_cst "${CMAKE_SOURCE_DIR}/boards/tang-nano-20k-z80/tang20k_z80_oss.cst")

  if(NXR_YOSYS_EXECUTABLE AND NXR_NEXTPNR_HIMBAECHEL_EXECUTABLE AND NXR_GOWIN_PACK_EXECUTABLE)
    set(_nxr_t20k_syn_json "${CMAKE_BINARY_DIR}/tang20k_z80_syn.json")
    set(_nxr_t20k_pnr_json "${CMAKE_BINARY_DIR}/tang20k_z80_pnr.json")
    set(_nxr_t20k_pnr_rpt "${CMAKE_BINARY_DIR}/tang20k_z80_pnr_report.json")
    set(_nxr_t20k_fs "${CMAKE_BINARY_DIR}/tang20k_z80.fs")

    string(JOIN " " _nxr_tv80_joined ${_nxr_t20k_tv80_files})
    string(JOIN " " _nxr_sv_joined ${_nxr_t20k_sv_files})

    add_custom_command(
      OUTPUT "${_nxr_t20k_syn_json}"
      COMMAND ${NXR_YOSYS_EXECUTABLE} -p
        "read_verilog ${_nxr_tv80_joined}; read_verilog -sv ${_nxr_sv_joined}; synth_gowin -top tang20k_z80_top -family gw2a -json ${_nxr_t20k_syn_json}"
      WORKING_DIRECTORY "${nxr_t20k_rom_dir}"
      DEPENDS "${nxr_t20k_rom_lo}" "${nxr_t20k_rom_hi}" ${_nxr_t20k_tv80_files} ${_nxr_t20k_sv_files}
      VERBATIM)

    add_custom_command(
      OUTPUT "${_nxr_t20k_pnr_json}" "${_nxr_t20k_pnr_rpt}"
      COMMAND ${NXR_NEXTPNR_HIMBAECHEL_EXECUTABLE}
        --json "${_nxr_t20k_syn_json}"
        --write "${_nxr_t20k_pnr_json}"
        --report "${_nxr_t20k_pnr_rpt}"
        --device GW2AR-LV18QN88C8/I7
        --vopt family=GW2A-18C
        --vopt "cst=${_nxr_t20k_cst}"
        --freq 27
      DEPENDS "${_nxr_t20k_syn_json}" "${_nxr_t20k_cst}"
      VERBATIM)

    add_custom_command(
      OUTPUT "${_nxr_t20k_fs}"
      COMMAND ${NXR_GOWIN_PACK_EXECUTABLE} -c -d GW2A-18C -o "${_nxr_t20k_fs}" "${_nxr_t20k_pnr_json}"
      DEPENDS "${_nxr_t20k_pnr_json}"
      VERBATIM)

    add_custom_target(tang20k_z80_bitstream DEPENDS "${_nxr_t20k_fs}")

    set(_nxr_tp20k_sv_files ${_nxr_t20k_sv_files} "${_nxr_t20k_rtl_dir}/tang_primer_20k_z80_top.sv")
    set(_nxr_tp20k_cst "${CMAKE_SOURCE_DIR}/boards/tang-primer-20k-z80/tang_primer_20k_z80_oss.cst")
    set(_nxr_tp20k_syn_json "${CMAKE_BINARY_DIR}/tang_primer_20k_z80_syn.json")
    set(_nxr_tp20k_pnr_json "${CMAKE_BINARY_DIR}/tang_primer_20k_z80_pnr.json")
    set(_nxr_tp20k_pnr_rpt "${CMAKE_BINARY_DIR}/tang_primer_20k_z80_pnr_report.json")
    set(_nxr_tp20k_fs "${CMAKE_BINARY_DIR}/tang_primer_20k_z80.fs")

    string(JOIN " " _nxr_tp20k_sv_joined ${_nxr_tp20k_sv_files})

    add_custom_command(
      OUTPUT "${_nxr_tp20k_syn_json}"
      COMMAND ${NXR_YOSYS_EXECUTABLE} -p
        "read_verilog ${_nxr_tv80_joined}; read_verilog -sv ${_nxr_tp20k_sv_joined}; synth_gowin -top tang_primer_20k_z80_top -family gw2a -json ${_nxr_tp20k_syn_json}"
      WORKING_DIRECTORY "${nxr_t20k_rom_dir}"
      DEPENDS "${nxr_t20k_rom_lo}" "${nxr_t20k_rom_hi}" ${_nxr_t20k_tv80_files} ${_nxr_tp20k_sv_files}
      VERBATIM)

    add_custom_command(
      OUTPUT "${_nxr_tp20k_pnr_json}" "${_nxr_tp20k_pnr_rpt}"
      COMMAND ${NXR_NEXTPNR_HIMBAECHEL_EXECUTABLE}
        --json "${_nxr_tp20k_syn_json}"
        --write "${_nxr_tp20k_pnr_json}"
        --report "${_nxr_tp20k_pnr_rpt}"
        --device GW2A-LV18PG256C8/I7
        --vopt family=GW2A-18C
        --vopt sspi_as_gpio
        --vopt "cst=${_nxr_tp20k_cst}"
        --freq 27
      DEPENDS "${_nxr_tp20k_syn_json}" "${_nxr_tp20k_cst}"
      VERBATIM)

    add_custom_command(
      OUTPUT "${_nxr_tp20k_fs}"
      COMMAND ${NXR_GOWIN_PACK_EXECUTABLE}
        -c -d GW2A-18C
        --sspi_as_gpio --mspi_as_gpio --ready_as_gpio --done_as_gpio
        -o "${_nxr_tp20k_fs}" "${_nxr_tp20k_pnr_json}"
      DEPENDS "${_nxr_tp20k_pnr_json}"
      VERBATIM)

    add_custom_target(tang_primer_20k_z80_bitstream DEPENDS "${_nxr_tp20k_fs}")
  endif()

  find_program(NXR_TANG20K_VERILATOR_EXECUTABLE NAMES z80_tang20k_verilator
    HINTS "${CMAKE_SOURCE_DIR}/build/host/verilator_z80_tang20k")
  if(NXR_TANG20K_VERILATOR_EXECUTABLE)
    add_custom_target(tang20k_z80_rtl_sim
      COMMAND ${NXR_TANG20K_VERILATOR_EXECUTABLE} --rom-dir "${nxr_t20k_rom_dir}"
      DEPENDS tang20k_z80_rom
      USES_TERMINAL VERBATIM)
  endif()
endif()
