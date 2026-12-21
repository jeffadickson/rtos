// Physical board wrapper for the Sipeed Tang Primer 20K Dock (GW2A-LV18PG256C8/I7).
`ifndef ROM_LO_FILE
`define ROM_LO_FILE "rom_lo.hex"
`endif
`ifndef ROM_HI_FILE
`define ROM_HI_FILE "rom_hi.hex"
`endif

module tang_primer_20k_z80_top #(
    parameter int UART_BAUD_DIV = 234,
    parameter int POR_CYCLES = 4096,
    parameter int DEBOUNCE_CYCLES = 270000,
    parameter ROM_LO_FILE = `ROM_LO_FILE,
    parameter ROM_HI_FILE = `ROM_HI_FILE
) (
    input  logic       clk,
    input  logic       btn_rst,
    input  logic       btn_user,
    output logic       uart_tx,
    input  logic       uart_rx,
    output logic [5:0] leds
);
    tang20k_z80_top #(
        .UART_BAUD_DIV(UART_BAUD_DIV),
        .POR_CYCLES(POR_CYCLES),
        .DEBOUNCE_CYCLES(DEBOUNCE_CYCLES),
        .BTN_ACTIVE_LOW(1'b1),
        .ROM_LO_FILE(ROM_LO_FILE),
        .ROM_HI_FILE(ROM_HI_FILE)
    ) u_top (.*);
endmodule
