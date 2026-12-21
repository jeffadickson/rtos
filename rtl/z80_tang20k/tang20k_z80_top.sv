// Physical board wrapper for the Sipeed Tang Nano 20K (GW2AR-LV18QN88C8/I7).
`ifndef ROM_LO_FILE
`define ROM_LO_FILE "rom_lo.hex"
`endif
`ifndef ROM_HI_FILE
`define ROM_HI_FILE "rom_hi.hex"
`endif

module tang20k_z80_top #(
    parameter int UART_BAUD_DIV = 234,
    parameter int POR_CYCLES = 4096,
    parameter int DEBOUNCE_CYCLES = 270000,
    parameter bit BTN_ACTIVE_LOW = 1'b0,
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
    localparam int POR_W = $clog2(POR_CYCLES + 1);
    localparam int DEB_W = $clog2(DEBOUNCE_CYCLES + 1);
    localparam logic [POR_W-1:0] POR_LAST = POR_W'(POR_CYCLES - 1);
    localparam logic [DEB_W-1:0] DEB_LAST = DEB_W'(DEBOUNCE_CYCLES - 1);

    wire btn_rst_act = BTN_ACTIVE_LOW ? ~btn_rst : btn_rst;
    wire btn_user_act = BTN_ACTIVE_LOW ? ~btn_user : btn_user;

    // Power-on reset counter and button synchronizers rely on FPGA configuration init (0).
    /* verilator lint_off PROCASSINIT */
    logic [POR_W-1:0] por_cnt = '0;
    logic             por_done = 1'b0;

    always_ff @(posedge clk) begin
        if (!por_done) begin
            if (por_cnt == POR_LAST) begin
                por_done <= 1'b1;
            end else begin
                por_cnt <= por_cnt + POR_W'(1);
            end
        end
    end

    // Synchronize and debounce reset and user push buttons after normalizing polarity to active-HIGH.
    logic [1:0]       rst_sync = 2'b00;
    logic             rst_deb = 1'b0;
    logic [DEB_W-1:0] rst_deb_cnt = '0;

    logic [1:0]       usr_sync = 2'b00;
    logic             usr_deb = 1'b0;
    logic             usr_deb_prev = 1'b0;
    logic [DEB_W-1:0] usr_deb_cnt = '0;
    /* verilator lint_on PROCASSINIT */

    always_ff @(posedge clk) begin
        rst_sync <= {rst_sync[0], btn_rst_act};
        if (rst_sync[1] == rst_deb) begin
            rst_deb_cnt <= '0;
        end else if (rst_deb_cnt == DEB_LAST) begin
            rst_deb <= rst_sync[1];
            rst_deb_cnt <= '0;
        end else begin
            rst_deb_cnt <= rst_deb_cnt + DEB_W'(1);
        end

        usr_sync <= {usr_sync[0], btn_user_act};
        usr_deb_prev <= usr_deb;
        if (usr_sync[1] == usr_deb) begin
            usr_deb_cnt <= '0;
        end else if (usr_deb_cnt == DEB_LAST) begin
            usr_deb <= usr_sync[1];
            usr_deb_cnt <= '0;
        end else begin
            usr_deb_cnt <= usr_deb_cnt + DEB_W'(1);
        end
    end

    wire rst_n = por_done && !rst_deb;
    wire btn_user_rise = usr_deb && !usr_deb_prev;

    logic       status_pass;
    logic       status_fail;
    logic       status_written;
    logic [7:0] status_code;
    logic [3:0] led_user;
    logic       cpu_halt_n;
    logic       uart_tx_act;
    logic       uart_rx_act;

    nexrt_z80_soc #(
        .UART_BAUD_DIV(UART_BAUD_DIV),
        .ROM_LO_FILE(ROM_LO_FILE),
        .ROM_HI_FILE(ROM_HI_FILE)
    ) u_soc (
        .clk(clk),
        .rst_n(rst_n),
        .btn_user(usr_deb),
        .btn_user_rise(btn_user_rise),
        .uart_tx(uart_tx),
        .uart_rx(uart_rx),
        .status_pass(status_pass),
        .status_fail(status_fail),
        .status_written(status_written),
        .status_code(status_code),
        .led_user(led_user),
        .cpu_halt_n(cpu_halt_n),
        .uart_tx_act(uart_tx_act),
        .uart_rx_act(uart_rx_act)
    );

    // Heartbeat and ~50 ms UART LED activity stretchers (active-HIGH internally).
    localparam int STRETCH_CYCLES = 1350000;
    localparam int STRETCH_W = $clog2(STRETCH_CYCLES + 1);
    localparam logic [STRETCH_W-1:0] STRETCH_LOAD = STRETCH_W'(STRETCH_CYCLES);

    logic [24:0]          hb_cnt;
    logic [STRETCH_W-1:0] tx_stretch;
    logic [STRETCH_W-1:0] rx_stretch;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            hb_cnt <= '0;
            tx_stretch <= '0;
            rx_stretch <= '0;
        end else begin
            hb_cnt <= hb_cnt + 25'd1;
            if (uart_tx_act) begin
                tx_stretch <= STRETCH_LOAD;
            end else if (tx_stretch != '0) begin
                tx_stretch <= tx_stretch - STRETCH_W'(1);
            end
            if (uart_rx_act) begin
                rx_stretch <= STRETCH_LOAD;
            end else if (rx_stretch != '0) begin
                rx_stretch <= rx_stretch - STRETCH_W'(1);
            end
        end
    end

    wire [5:0] leds_active_high = {
        ~cpu_halt_n,
        status_fail,
        status_pass,
        (rx_stretch != '0) || led_user[0],
        (tx_stretch != '0),
        hb_cnt[24]
    };

    // Onboard LEDs on Tang Nano 20K are active-LOW.
    assign leds = ~leds_active_high;

    wire _unused_top = &{1'b0, status_written, status_code, led_user[3:1]};
endmodule
