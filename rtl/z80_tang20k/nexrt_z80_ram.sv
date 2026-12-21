// Synchronous single-port byte-wide RAM inferred into Gowin BSRAM.
module nexrt_z80_ram #(
    parameter int ADDR_BITS = 14
) (
    input  logic                 clk,
    input  logic                 we,
    input  logic [ADDR_BITS-1:0] addr,
    input  logic [7:0]           wdata,
    output logic [7:0]           rdata
);
    localparam int DEPTH = 1 << ADDR_BITS;
    logic [7:0] mem [0:DEPTH-1];

    always_ff @(posedge clk) begin
        if (we) begin
            mem[addr] <= wdata;
        end
        rdata <= mem[addr];
    end
endmodule
