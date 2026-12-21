// SPDX-License-Identifier: BSD-2-Clause
// Lint/integration wrapper binding nexrt_axi_lite_if.slave to nexrt_flash_subsys_axi_if
// so Verilator --lint-only -Wall verifies the SystemVerilog interface modport cleanly.
`timescale 1ns/1ps

module flash_axi_if_tb #(
    parameter logic [31:0] BASE_ADDR        = 32'h1002_0000,
    parameter bit          ENABLE_SPI       = 1'b1,
    parameter int unsigned SPI_NUM_CS       = 2,
    parameter bit          ENABLE_ONFI_NAND = 1'b1,
    parameter bit          NAND_HW_ECC      = 1'b1,
    parameter bit          ENABLE_CFI_NOR   = 1'b1,
    parameter int unsigned NOR_ADDR_BITS    = 24
) (
    input  logic                     clk,
    input  logic                     rst_n,

    input  logic [31:0]              s_axi_awaddr,
    input  logic                     s_axi_awvalid,
    output logic                     s_axi_awready,
    input  logic [31:0]              s_axi_wdata,
    input  logic [3:0]               s_axi_wstrb,
    input  logic                     s_axi_wvalid,
    output logic                     s_axi_wready,
    output logic [1:0]               s_axi_bresp,
    output logic                     s_axi_bvalid,
    input  logic                     s_axi_bready,

    input  logic [31:0]              s_axi_araddr,
    input  logic                     s_axi_arvalid,
    output logic                     s_axi_arready,
    output logic [31:0]              s_axi_rdata,
    output logic [1:0]               s_axi_rresp,
    output logic                     s_axi_rvalid,
    input  logic                     s_axi_rready,

    output logic                     spi_sclk,
    output logic                     spi_mosi,
    input  logic                     spi_miso,
    output logic [SPI_NUM_CS-1:0]    spi_cs_n,
    output logic                     spi_wp_n,
    output logic                     spi_hold_n,

    output logic                     nand_ce_n,
    output logic                     nand_cle,
    output logic                     nand_ale,
    output logic                     nand_we_n,
    output logic                     nand_re_n,
    output logic                     nand_wp_n,
    output logic [7:0]               nand_dq_out,
    output logic                     nand_dq_oe,
    input  logic [7:0]               nand_dq_in,
    input  logic                     nand_rb_n,

    output logic [NOR_ADDR_BITS-1:0] nor_addr,
    output logic                     nor_ce_n,
    output logic                     nor_oe_n,
    output logic                     nor_we_n,
    output logic                     nor_reset_n,
    output logic                     nor_wp_n,
    output logic [15:0]              nor_dq_out,
    output logic                     nor_dq_oe,
    input  logic [15:0]              nor_dq_in,
    input  logic                     nor_ry_by_n,

    output logic                     flash_irq
);
    nexrt_axi_lite_if #(
        .ADDR_W(32),
        .DATA_W(32)
    ) u_axi_if (
        .clk   (clk),
        .rst_n (rst_n)
    );

    assign u_axi_if.awaddr  = s_axi_awaddr;
    assign u_axi_if.awvalid = s_axi_awvalid;
    assign s_axi_awready    = u_axi_if.awready;
    assign u_axi_if.wdata   = s_axi_wdata;
    assign u_axi_if.wstrb   = s_axi_wstrb;
    assign u_axi_if.wvalid  = s_axi_wvalid;
    assign s_axi_wready     = u_axi_if.wready;
    assign s_axi_bresp      = u_axi_if.bresp;
    assign s_axi_bvalid     = u_axi_if.bvalid;
    assign u_axi_if.bready  = s_axi_bready;
    assign u_axi_if.araddr  = s_axi_araddr;
    assign u_axi_if.arvalid = s_axi_arvalid;
    assign s_axi_arready    = u_axi_if.arready;
    assign s_axi_rdata      = u_axi_if.rdata;
    assign s_axi_rresp      = u_axi_if.rresp;
    assign s_axi_rvalid     = u_axi_if.rvalid;
    assign u_axi_if.rready  = s_axi_rready;

    nexrt_flash_subsys_axi_if #(
        .BASE_ADDR        (BASE_ADDR),
        .ENABLE_SPI       (ENABLE_SPI),
        .SPI_NUM_CS       (SPI_NUM_CS),
        .ENABLE_ONFI_NAND (ENABLE_ONFI_NAND),
        .NAND_HW_ECC      (NAND_HW_ECC),
        .ENABLE_CFI_NOR   (ENABLE_CFI_NOR),
        .NOR_ADDR_BITS    (NOR_ADDR_BITS)
    ) u_dut (
        .s_axi       (u_axi_if.slave),
        .spi_sclk    (spi_sclk),
        .spi_mosi    (spi_mosi),
        .spi_miso    (spi_miso),
        .spi_cs_n    (spi_cs_n),
        .spi_wp_n    (spi_wp_n),
        .spi_hold_n  (spi_hold_n),
        .nand_ce_n   (nand_ce_n),
        .nand_cle    (nand_cle),
        .nand_ale    (nand_ale),
        .nand_we_n   (nand_we_n),
        .nand_re_n   (nand_re_n),
        .nand_wp_n   (nand_wp_n),
        .nand_dq_out (nand_dq_out),
        .nand_dq_oe  (nand_dq_oe),
        .nand_dq_in  (nand_dq_in),
        .nand_rb_n   (nand_rb_n),
        .nor_addr    (nor_addr),
        .nor_ce_n    (nor_ce_n),
        .nor_oe_n    (nor_oe_n),
        .nor_we_n    (nor_we_n),
        .nor_reset_n (nor_reset_n),
        .nor_wp_n    (nor_wp_n),
        .nor_dq_out  (nor_dq_out),
        .nor_dq_oe   (nor_dq_oe),
        .nor_dq_in   (nor_dq_in),
        .nor_ry_by_n (nor_ry_by_n),
        .flash_irq   (flash_irq)
    );
endmodule
