set_device GW2A-LV18PG256C8/I7 -name GW2A-18C

add_file ../../rtl/z80_tang20k/third_party/tv80/tv80_alu.v
add_file ../../rtl/z80_tang20k/third_party/tv80/tv80_mcode.v
add_file ../../rtl/z80_tang20k/third_party/tv80/tv80_reg.v
add_file ../../rtl/z80_tang20k/third_party/tv80/tv80_core.v
add_file ../../rtl/z80_tang20k/third_party/tv80/tv80s.v
add_file ../../rtl/z80_tang20k/nexrt_z80_rom.sv
add_file ../../rtl/z80_tang20k/nexrt_z80_ram.sv
add_file ../../rtl/z80_tang20k/nexrt_z80_uart.sv
add_file ../../rtl/z80_tang20k/nexrt_z80_soc.sv
add_file ../../rtl/z80_tang20k/tang20k_z80_top.sv
add_file ../../rtl/z80_tang20k/tang_primer_20k_z80_top.sv
add_file tang_primer_20k_z80.cst
add_file tang_primer_20k_z80.sdc

set_option -synthesis_tool gowinsynthesis
set_option -output_base_name tang_primer_20k_z80
set_option -verilog_std sysv2017
set_option -top_module tang_primer_20k_z80_top
set_option -use_mspi_as_gpio 1
set_option -use_sspi_as_gpio 1
set_option -use_ready_as_gpio 1
set_option -use_done_as_gpio 1

run all
