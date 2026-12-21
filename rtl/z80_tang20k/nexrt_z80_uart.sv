// 8N1 UART with circular TX/RX FIFOs for Tang Nano 20K (115200 baud @ 27 MHz).
module nexrt_z80_uart #(
    parameter int BAUD_DIV = 234,
    parameter int TX_FIFO_DEPTH = 64,
    parameter int RX_FIFO_DEPTH = 16
) (
    input  logic       clk,
    input  logic       rst_n,
    input  logic       tx_push,
    input  logic [7:0] tx_data,
    output logic       tx_ready,
    output logic       tx_idle,
    output logic       tx_full,
    input  logic       rx_pop,
    output logic [7:0] rx_data,
    output logic       rx_valid,
    output logic       rx_irq_pulse,
    output logic       uart_tx,
    input  logic       uart_rx,
    output logic       tx_activity,
    output logic       rx_activity
);
    localparam int TX_PTR_W = $clog2(TX_FIFO_DEPTH);
    localparam int TX_CNT_W = $clog2(TX_FIFO_DEPTH + 1);
    localparam int RX_PTR_W = $clog2(RX_FIFO_DEPTH);
    localparam int RX_CNT_W = $clog2(RX_FIFO_DEPTH + 1);
    localparam int BAUD_W = $clog2(BAUD_DIV + 1);
    localparam int HALF_DIV = BAUD_DIV / 2;

    localparam logic [TX_CNT_W-1:0] TX_DEPTH_VAL = TX_CNT_W'(TX_FIFO_DEPTH);
    localparam logic [RX_CNT_W-1:0] RX_DEPTH_VAL = RX_CNT_W'(RX_FIFO_DEPTH);
    localparam logic [BAUD_W-1:0]   BAUD_LAST    = BAUD_W'(BAUD_DIV - 1);
    localparam logic [BAUD_W-1:0]   HALF_LAST    = BAUD_W'(HALF_DIV - 1);

    // TX FIFO and serializer.
    logic [7:0]          tx_mem [0:TX_FIFO_DEPTH-1];
    logic [TX_PTR_W-1:0] tx_wr_ptr;
    logic [TX_PTR_W-1:0] tx_rd_ptr;
    logic [TX_CNT_W-1:0] tx_count;
    logic                tx_active;
    logic [9:0]          tx_shift;
    logic [3:0]          tx_bit_idx;
    logic [BAUD_W-1:0]   tx_baud_cnt;

    wire tx_empty = (tx_count == '0);
    wire tx_do_push = tx_push && !tx_full;
    wire tx_do_pop = !tx_active && !tx_empty;

    assign tx_full = (tx_count == TX_DEPTH_VAL);
    assign tx_ready = !tx_full;
    assign tx_idle = tx_empty && !tx_active;
    assign uart_tx = tx_active ? tx_shift[0] : 1'b1;
    assign tx_activity = tx_active;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            tx_wr_ptr <= '0;
            tx_rd_ptr <= '0;
            tx_count <= '0;
            tx_active <= 1'b0;
            tx_shift <= 10'h3FF;
            tx_bit_idx <= 4'd0;
            tx_baud_cnt <= '0;
        end else begin
            if (tx_do_push) begin
                tx_mem[tx_wr_ptr] <= tx_data;
                tx_wr_ptr <= tx_wr_ptr + TX_PTR_W'(1);
            end

            if (tx_do_pop) begin
                tx_shift <= {1'b1, tx_mem[tx_rd_ptr], 1'b0};
                tx_rd_ptr <= tx_rd_ptr + TX_PTR_W'(1);
                tx_active <= 1'b1;
                tx_bit_idx <= 4'd0;
                tx_baud_cnt <= '0;
            end else if (tx_active) begin
                if (tx_baud_cnt == BAUD_LAST) begin
                    tx_baud_cnt <= '0;
                    if (tx_bit_idx == 4'd9) begin
                        tx_active <= 1'b0;
                        tx_shift <= 10'h3FF;
                        tx_bit_idx <= 4'd0;
                    end else begin
                        tx_shift <= {1'b1, tx_shift[9:1]};
                        tx_bit_idx <= tx_bit_idx + 4'd1;
                    end
                end else begin
                    tx_baud_cnt <= tx_baud_cnt + BAUD_W'(1);
                end
            end

            case ({tx_do_push, tx_do_pop})
                2'b10: tx_count <= tx_count + TX_CNT_W'(1);
                2'b01: tx_count <= tx_count - TX_CNT_W'(1);
                default: ;
            endcase
        end
    end

    // RX synchronizer, deserializer, and FIFO.
    typedef enum logic [1:0] {
        RX_IDLE  = 2'd0,
        RX_START = 2'd1,
        RX_DATA  = 2'd2,
        RX_STOP  = 2'd3
    } rx_state_t;

    logic [1:0]          rx_sync;
    rx_state_t           rx_state;
    logic [BAUD_W-1:0]   rx_baud_cnt;
    logic [2:0]          rx_bit_idx;
    logic [7:0]          rx_shift;
    logic [7:0]          rx_mem [0:RX_FIFO_DEPTH-1];
    logic [RX_PTR_W-1:0] rx_wr_ptr;
    logic [RX_PTR_W-1:0] rx_rd_ptr;
    logic [RX_CNT_W-1:0] rx_count;
    logic                rx_push_en;

    wire rx_empty = (rx_count == '0);
    wire rx_full = (rx_count == RX_DEPTH_VAL);
    wire rx_do_pop = rx_pop && !rx_empty;

    assign rx_valid = !rx_empty;
    assign rx_data = rx_empty ? 8'h00 : rx_mem[rx_rd_ptr];
    assign rx_irq_pulse = rx_push_en;
    assign rx_activity = rx_push_en;

    always_ff @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            rx_sync <= 2'b11;
            rx_state <= RX_IDLE;
            rx_baud_cnt <= '0;
            rx_bit_idx <= 3'd0;
            rx_shift <= 8'h00;
            rx_wr_ptr <= '0;
            rx_rd_ptr <= '0;
            rx_count <= '0;
            rx_push_en <= 1'b0;
        end else begin
            rx_sync <= {rx_sync[0], uart_rx};
            rx_push_en <= 1'b0;

            case (rx_state)
                RX_IDLE: begin
                    rx_baud_cnt <= '0;
                    rx_bit_idx <= 3'd0;
                    if (!rx_sync[1]) begin
                        rx_state <= RX_START;
                    end
                end

                RX_START: begin
                    if (rx_baud_cnt == HALF_LAST) begin
                        rx_baud_cnt <= '0;
                        if (!rx_sync[1]) begin
                            rx_state <= RX_DATA;
                        end else begin
                            rx_state <= RX_IDLE;
                        end
                    end else begin
                        rx_baud_cnt <= rx_baud_cnt + BAUD_W'(1);
                    end
                end

                RX_DATA: begin
                    if (rx_baud_cnt == BAUD_LAST) begin
                        rx_baud_cnt <= '0;
                        rx_shift <= {rx_sync[1], rx_shift[7:1]};
                        if (rx_bit_idx == 3'd7) begin
                            rx_state <= RX_STOP;
                        end else begin
                            rx_bit_idx <= rx_bit_idx + 3'd1;
                        end
                    end else begin
                        rx_baud_cnt <= rx_baud_cnt + BAUD_W'(1);
                    end
                end

                RX_STOP: begin
                    if (rx_baud_cnt == BAUD_LAST) begin
                        rx_baud_cnt <= '0;
                        rx_state <= RX_IDLE;
                        if (rx_sync[1] && !rx_full) begin
                            rx_mem[rx_wr_ptr] <= rx_shift;
                            rx_wr_ptr <= rx_wr_ptr + RX_PTR_W'(1);
                            rx_push_en <= 1'b1;
                        end
                    end else begin
                        rx_baud_cnt <= rx_baud_cnt + BAUD_W'(1);
                    end
                end
            endcase

            if (rx_do_pop) begin
                rx_rd_ptr <= rx_rd_ptr + RX_PTR_W'(1);
            end

            case ({rx_push_en, rx_do_pop})
                2'b10: rx_count <= rx_count + RX_CNT_W'(1);
                2'b01: rx_count <= rx_count - RX_CNT_W'(1);
                default: ;
            endcase
        end
    end
endmodule
