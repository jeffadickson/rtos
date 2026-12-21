// Single-hart Z80 SoC for Sipeed Tang Nano 20K (TV80 + 48 KiB ROM + 16 KiB RAM
// + 115200 8N1 UART + 64-bit monotonic timer/comparator + IM 1 IRQ controller).
module nexrt_z80_soc #(
    parameter int UART_BAUD_DIV = 234,
    parameter ROM_LO_FILE = "rom_lo.hex",
    parameter ROM_HI_FILE = "rom_hi.hex"
) (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       btn_user,
    input  logic       btn_user_rise,
    output logic       uart_tx,
    input  logic       uart_rx,
    output logic       status_pass,
    output logic       status_fail,
    output logic       status_written,
    output logic [7:0] status_code,
    output logic [3:0] led_user,
    output logic       cpu_halt_n,
    output logic       uart_tx_act,
    output logic       uart_rx_act
);
    // TV80s CPU bus signals.
    logic        m1_n;
    logic        mreq_n;
    logic        iorq_n;
    logic        rd_n;
    logic        wr_n;
    logic        rfsh_n;
    logic        busak_n;
    logic [15:0] cpu_addr;
    logic [7:0]  cpu_dout;
    logic [7:0]  cpu_di;
    logic        int_n;

    // Memory signals: 0x0000..0x7FFF ROM_LO (32 KiB), 0x8000..0xBFFF ROM_HI (16 KiB),
    // 0xC000..0xFFFF RAM (16 KiB).
    logic [7:0] rom_lo_rdata;
    logic [7:0] rom_hi_rdata;
    logic [7:0] ram_rdata;
    logic [1:0] mem_region_q;
    logic [7:0] mem_rdata;

    wire ram_we = (~mreq_n) && (~wr_n) && (cpu_addr[15:14] == 2'b11);

    nexrt_z80_rom #(
        .ADDR_BITS(15),
        .INIT_FILE(ROM_LO_FILE),
        .PLUSARG_NAME("ROM_LO")
    ) u_rom_lo (
        .clk(clk),
        .addr(cpu_addr[14:0]),
        .rdata(rom_lo_rdata)
    );

    nexrt_z80_rom #(
        .ADDR_BITS(14),
        .INIT_FILE(ROM_HI_FILE),
        .PLUSARG_NAME("ROM_HI")
    ) u_rom_hi (
        .clk(clk),
        .addr(cpu_addr[13:0]),
        .rdata(rom_hi_rdata)
    );

    nexrt_z80_ram #(
        .ADDR_BITS(14)
    ) u_ram (
        .clk(clk),
        .we(ram_we),
        .addr(cpu_addr[13:0]),
        .wdata(cpu_dout),
        .rdata(ram_rdata)
    );

    always_ff @(posedge clk) begin
        mem_region_q <= cpu_addr[15:14];
    end

    always_comb begin
        case (mem_region_q)
            2'b00, 2'b01: mem_rdata = rom_lo_rdata;
            2'b10:        mem_rdata = rom_hi_rdata;
            2'b11:        mem_rdata = ram_rdata;
        endcase
    end

    // Edge detection for TV80s IOWait=1 multi-cycle I/O strobes.
    wire io_wr_raw = (~iorq_n) && (~wr_n) && m1_n;
    wire io_rd_raw = (~iorq_n) && (~rd_n) && m1_n;
    wire int_ack   = (~iorq_n) && (~m1_n);

    logic       io_wr_prev;
    logic       io_rd_prev;
    logic [7:0] io_rd_port;

    wire io_wr_pulse = io_wr_raw && !io_wr_prev;
    wire io_rd_fall  = !io_rd_raw && io_rd_prev;
    wire [7:0] io_port = cpu_addr[7:0];

    // UART transceiver.
    logic       uart_tx_ready;
    logic       uart_tx_idle;
    logic       uart_tx_full;
    logic [7:0] uart_rx_data;
    logic       uart_rx_valid;
    logic       uart_rx_irq_pulse;

    wire uart_tx_push = io_wr_pulse && (io_port == 8'h00);
    wire uart_rx_pop  = io_rd_fall && (io_rd_port == 8'h00);

    nexrt_z80_uart #(
        .BAUD_DIV(UART_BAUD_DIV),
        .TX_FIFO_DEPTH(64),
        .RX_FIFO_DEPTH(16)
    ) u_uart (
        .clk(clk),
        .rst_n(rst_n),
        .tx_push(uart_tx_push),
        .tx_data(cpu_dout),
        .tx_ready(uart_tx_ready),
        .tx_idle(uart_tx_idle),
        .tx_full(uart_tx_full),
        .rx_pop(uart_rx_pop),
        .rx_data(uart_rx_data),
        .rx_valid(uart_rx_valid),
        .rx_irq_pulse(uart_rx_irq_pulse),
        .uart_tx(uart_tx),
        .uart_rx(uart_rx),
        .tx_activity(uart_tx_act),
        .rx_activity(uart_rx_act)
    );

    // IRQ controller and 64-bit monotonic timer/comparator.
    logic [1:0]  irq_ctrl;
    logic [7:0]  ext_enable;
    logic [7:0]  ext_pending;
    logic [63:0] timer_counter;
    logic [63:0] latched_now;
    logic [55:0] staged_compare;
    logic [63:0] timer_compare;
    logic        timer_armed;
    logic        timer_pending;

    wire timer_irq = timer_pending && irq_ctrl[0];
    wire ext_irq   = ((ext_pending & ext_enable) != 8'h00) && irq_ctrl[1];
    wire irq_asserted = timer_irq || ext_irq;
    wire [7:0] irq_cause = timer_irq ? 8'd15 : (ext_irq ? 8'd16 : 8'd0);

    assign int_n = ~irq_asserted;

    // Combine I/O writes with asynchronous hardware IRQ pulses without dropping either.
    logic [7:0] hw_irq_pulse;
    logic [7:0] next_ext_pending;
    logic [63:0] next_compare;

    always_comb begin
        hw_irq_pulse = 8'h00;
        hw_irq_pulse[1] = uart_rx_irq_pulse;
        hw_irq_pulse[2] = btn_user_rise;

        next_ext_pending = ext_pending;
        if (io_wr_pulse && (io_port == 8'h14)) begin
            next_ext_pending = next_ext_pending & ~cpu_dout;
        end
        if (io_wr_pulse && (io_port == 8'h13)) begin
            next_ext_pending = next_ext_pending | cpu_dout;
        end
        next_ext_pending = next_ext_pending | hw_irq_pulse;
        next_compare = {cpu_dout, staged_compare};
    end

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            io_wr_prev <= 1'b0;
            io_rd_prev <= 1'b0;
            io_rd_port <= 8'h00;
            status_pass <= 1'b0;
            status_fail <= 1'b0;
            status_written <= 1'b0;
            status_code <= 8'h00;
            led_user <= 4'h0;
            irq_ctrl <= 2'b00;
            ext_enable <= 8'h00;
            ext_pending <= 8'h00;
            timer_counter <= 64'd0;
            latched_now <= 64'd0;
            staged_compare <= 56'd0;
            timer_compare <= 64'd0;
            timer_armed <= 1'b0;
            timer_pending <= 1'b0;
        end else begin
            io_wr_prev <= io_wr_raw;
            io_rd_prev <= io_rd_raw;
            if (io_rd_raw && !io_rd_prev) begin
                io_rd_port <= io_port;
            end

            status_written <= 1'b0;
            timer_counter <= timer_counter + 64'd1;
            ext_pending <= next_ext_pending;

            if (timer_armed && (timer_counter >= timer_compare)) begin
                timer_pending <= 1'b1;
            end

            if (io_wr_pulse) begin
                case (io_port)
                    8'h01: begin
                        status_code <= cpu_dout;
                        status_written <= 1'b1;
                        status_pass <= (cpu_dout == 8'h00);
                        status_fail <= (cpu_dout != 8'h00);
                    end
                    8'h03: led_user <= cpu_dout[3:0];
                    8'h11: irq_ctrl <= cpu_dout[1:0];
                    8'h12: ext_enable <= cpu_dout;
                    8'h20: latched_now <= timer_counter;
                    8'h28: staged_compare[7:0]   <= cpu_dout;
                    8'h29: staged_compare[15:8]  <= cpu_dout;
                    8'h2A: staged_compare[23:16] <= cpu_dout;
                    8'h2B: staged_compare[31:24] <= cpu_dout;
                    8'h2C: staged_compare[39:32] <= cpu_dout;
                    8'h2D: staged_compare[47:40] <= cpu_dout;
                    8'h2E: staged_compare[55:48] <= cpu_dout;
                    8'h2F: begin
                        timer_compare <= next_compare;
                        timer_armed <= 1'b1;
                        timer_pending <= (timer_counter >= next_compare);
                    end
                    default: ;
                endcase
            end
        end
    end

    // Combinational I/O read mux.
    logic [7:0] io_rdata;
    always_comb begin
        case (io_port)
            8'h00:   io_rdata = uart_rx_data;
            8'h01:   io_rdata = {5'b10100, status_fail, status_pass, btn_user};
            8'h02:   io_rdata = {4'b0000, uart_tx_full, uart_rx_valid, uart_tx_idle, uart_tx_ready};
            8'h03:   io_rdata = {4'b0000, led_user};
            8'h10:   io_rdata = irq_cause;
            8'h11:   io_rdata = {6'b000000, irq_ctrl};
            8'h12:   io_rdata = ext_enable;
            8'h13:   io_rdata = ext_pending;
            8'h20:   io_rdata = latched_now[7:0];
            8'h21:   io_rdata = latched_now[15:8];
            8'h22:   io_rdata = latched_now[23:16];
            8'h23:   io_rdata = latched_now[31:24];
            8'h24:   io_rdata = latched_now[39:32];
            8'h25:   io_rdata = latched_now[47:40];
            8'h26:   io_rdata = latched_now[55:48];
            8'h27:   io_rdata = latched_now[63:56];
            8'h28:   io_rdata = {6'b000000, timer_pending, timer_armed};
            default: io_rdata = 8'hFF;
        endcase
    end

    always_comb begin
        if (int_ack) begin
            cpu_di = 8'hFF; // IM 1 RST 38h
        end else if (io_rd_raw) begin
            cpu_di = io_rdata;
        end else begin
            cpu_di = mem_rdata;
        end
    end

    // TV80s core (Mode 0 = Z80, T2Write = 1, IOWait = 1).
    tv80s #(
        .Mode(0),
        .T2Write(1),
        .IOWait(1)
    ) u_cpu (
        .m1_n(m1_n),
        .mreq_n(mreq_n),
        .iorq_n(iorq_n),
        .rd_n(rd_n),
        .wr_n(wr_n),
        .rfsh_n(rfsh_n),
        .halt_n(cpu_halt_n),
        .busak_n(busak_n),
        .A(cpu_addr),
        .dout(cpu_dout),
        .reset_n(rst_n),
        .clk(clk),
        .wait_n(1'b1),
        .int_n(int_n),
        .nmi_n(1'b1),
        .busrq_n(1'b1),
        .di(cpu_di)
    );

    wire _unused_cpu = &{1'b0, rfsh_n, busak_n};
endmodule
