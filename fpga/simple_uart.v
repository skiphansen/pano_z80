module simple_uart(
    input wire clk,
    input wire rst,
    input wire wstrb,
    output reg ready,
    input wire [7:0] dat,
    output wire txd,
    // Receiver.  A read takes the oldest character out of a 16 character
    // FIFO: rdat[7:0] is the character, rdat[8] is 1 if there was one.
    // Characters that arrive while the FIFO is full are lost.
    input wire rstrb,
    output reg rready,
    output reg [8:0] rdat,
    input wire rxd
    );

    // 100MHz 115200 / 50MHz 57600: 868 - 1
    //localparam UART_DIV = 10'd867;
    
    // 100MHz 230400 / 50MHz 115200: 434 - 1
    //localparam UART_DIV = 10'd433;

    // 50MHz 230400 / 25MHz 115200: 217 - 1
    //localparam UART_DIV = 10'd216;

    // 25MHz 921600: 27 - 1 (925926 baud, 0.5% fast)
    localparam UART_DIV = 10'd26;

    reg [9:0] counter;
    reg [3:0] tx_count;
    reg last_wstrb;
    reg [10:0] shift_reg;
    always@(posedge clk) begin
        if (rst) begin
            counter <= UART_DIV;
            tx_count <= 0;
            ready <= 1'b0;
            shift_reg <= 11'b11111111111;
        end
        else
            if (counter != 10'd0) begin
                counter <= counter - 1;
                last_wstrb <= wstrb;
                ready <= 1'b0;
                if (!last_wstrb && wstrb) begin
                              // Stop, Data, Start, Idle
                    shift_reg <= {1'b1, dat, 1'b0, 1'b1};
                    tx_count <= 4'd11;
                end
            end
            else begin
                shift_reg <= {1'b1, shift_reg[10:1]};
                counter <= UART_DIV;
                if (tx_count != 0)
                    tx_count <= tx_count - 1;
                if (tx_count == 1)
                    ready <= 1'b1; // ready only pulse 1 clock
            end
    end
    
    assign txd = shift_reg[0];

    // Receiver: 8N1 at the same rate as the transmitter
    reg [2:0] rx_sync;          // rxd is asynchronous to clk
    wire rx = rx_sync[2];
    reg rx_last;
    reg rx_busy;
    reg [9:0] rx_counter;
    reg [3:0] rx_bit;           // 0: start bit, 1-8: data, 9: stop bit
    reg [7:0] rx_shift;

    reg [7:0] fifo [0:15];
    reg [4:0] fifo_wr;          // one bit more than the address, to tell
    reg [4:0] fifo_rd;          // full from empty
    wire fifo_empty = fifo_wr == fifo_rd;
    wire fifo_full = fifo_wr == {!fifo_rd[4], fifo_rd[3:0]};
    wire rx_sample = rx_busy && rx_counter == 10'd0;
    wire rx_done = rx_sample && rx_bit == 4'd9 && rx;   // valid stop bit
    wire fifo_push = rx_done && !fifo_full;

    always@(posedge clk) begin
        if (fifo_push)
            fifo[fifo_wr[3:0]] <= rx_shift;
    end

    always@(posedge clk) begin
        if (rst) begin
            rx_sync <= 3'b111;
            rx_last <= 1'b1;
            rx_busy <= 1'b0;
            rx_counter <= 10'd0;
            rx_bit <= 4'd0;
            rx_shift <= 8'd0;
            fifo_wr <= 5'd0;
            fifo_rd <= 5'd0;
            rready <= 1'b0;
            rdat <= 9'd0;
        end
        else begin
            rx_sync <= {rx_sync[1:0], rxd};
            rx_last <= rx;
            if (!rx_busy) begin
                if (rx_last && !rx) begin
                    // Start bit: sample each bit in its middle
                    rx_busy <= 1'b1;
                    rx_counter <= UART_DIV / 2;
                    rx_bit <= 4'd0;
                end
            end
            else if (!rx_sample)
                rx_counter <= rx_counter - 10'd1;
            else begin
                rx_counter <= UART_DIV;
                rx_bit <= rx_bit + 4'd1;
                if (rx_bit == 4'd0) begin
                    if (rx)
                        rx_busy <= 1'b0;    // only a glitch
                end
                else if (rx_bit == 4'd9)
                    rx_busy <= 1'b0;
                else
                    rx_shift <= {rx, rx_shift[7:1]};
            end
            if (fifo_push)
                fifo_wr <= fifo_wr + 5'd1;

            // rready is a one clock pulse, with rdat valid
            rready <= rstrb && !rready;
            if (rstrb && !rready) begin
                rdat <= {!fifo_empty, fifo_empty ? 8'd0 : fifo[fifo_rd[3:0]]};
                if (!fifo_empty)
                    fifo_rd <= fifo_rd + 5'd1;
            end
        end
    end

endmodule
