// Synchronous single-port byte-wide ROM inferred into Gowin BSRAM.
// Under Verilator, supports runtime +ROM_LO / +ROM_HI plusarg overrides.
module nexrt_z80_rom #(
    parameter int ADDR_BITS = 15,
    parameter INIT_FILE = "",
    parameter PLUSARG_NAME = ""
) (
    input  logic                 clk,
    input  logic [ADDR_BITS-1:0] addr,
    output logic [7:0]           rdata
);
    localparam int DEPTH = 1 << ADDR_BITS;
    logic [7:0] mem [0:DEPTH-1];

`ifdef VERILATOR
    string init_override;
    int idx;
    initial begin
        for (idx = 0; idx < DEPTH; idx = idx + 1) begin
            mem[idx] = 8'h00;
        end
        if (PLUSARG_NAME == "ROM_LO" && $value$plusargs("ROM_LO=%s", init_override)) begin
            $readmemh(init_override, mem);
        end else if (PLUSARG_NAME == "ROM_HI" && $value$plusargs("ROM_HI=%s", init_override)) begin
            $readmemh(init_override, mem);
        end else if (INIT_FILE != "") begin
            $readmemh(INIT_FILE, mem);
        end
    end
`else
    initial begin
        if (INIT_FILE != "") begin
            $readmemh(INIT_FILE, mem);
        end
    end
`endif

    always_ff @(posedge clk) begin
        rdata <= mem[addr];
    end
endmodule
