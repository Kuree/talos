// RUN: talos -O3 --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=MERGE
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Write edges are odd and read edges are even. Reset is released between
// edges. Both pointers wrap four times in 64 transfers through eight slots.
// MERGE: talos coalesce-drivers: {{.*}}merged=8
// CHECK: 64 64 2080 0 1 1
module top;
  bit wc, rc, rst_n, full, empty, filled;
  bit [3:0] wb, rb, wg, rg, w1, w2, r1, r2;
  wire [3:0] wptr, rptr;
  int mem[8];
  int sent, received, sum, order_errors, w_errors, r_errors, n = 64;
  always #3 wc = !wc;
  initial begin
    #1;
    forever #5 rc = !rc;
  end

  function automatic bit [3:0] gray(bit [3:0] b);
    return b ^ (b >> 1);
  endfunction
  for (genvar i = 0; i < 4; i++) begin
    assign wptr[i] = wg[i];
    assign rptr[i] = rg[i];
  end

  wire push = !full && sent < n;
  wire [3:0] wn = wb + push;
  wire [3:0] rn = rb + !empty;
  always_ff @(posedge wc or negedge rst_n)
    if (!rst_n) begin
      wb <= 0; wg <= 0; r1 <= 0; r2 <= 0;
      full <= 0; filled <= 0; sent <= 0;
    end else begin
      r1 <= rptr; r2 <= r1;
      wb <= wn;
      wg <= gray(wn);
      full <= gray(wn) == (r2 ^ 4'b1100);
      if (full) filled <= 1;
      if (push) begin
        mem[wb[2:0]] <= sent + 1;
        sent <= sent + 1;
      end
    end

  always_ff @(posedge rc or negedge rst_n)
    if (!rst_n) begin
      rb <= 0; rg <= 0; w1 <= 0; w2 <= 0;
      empty <= 1; received <= 0; sum <= 0; order_errors <= 0;
    end else begin
      w1 <= wptr; w2 <= w1;
      rb <= rn;
      rg <= rn ^ (rn >> 1);
      empty <= gray(rn) == w2;
      if (!empty) begin
        if (mem[rb[2:0]] != received + 1) order_errors <= order_errors + 1;
        sum <= sum + mem[rb[2:0]];
        received <= received + 1;
      end
    end

  assert property (@(posedge wc) disable iff (!rst_n)
                   $onehot0(wptr ^ $past(wptr))) else w_errors++;
  assert property (@(posedge rc) disable iff (!rst_n)
                   $countones(rptr ^ $past(rptr)) <= 1) else r_errors++;
  assert property (@(posedge wc) disable iff (!rst_n || ^wptr)
                   push |=> $onehot0(wptr ^ $past(wptr))) else w_errors++;
  assert property (@(posedge rc) disable iff (!rst_n || rptr == 4'h4)
                   !empty |=> $countones(rptr ^ $past(rptr)) <= 1) else r_errors++;
  initial begin
    void'($value$plusargs("n=%d", n));
    #8 rst_n = 1;
    // Interrupt traffic after four pushes. Both synchronizers see reset
    // for at least two rising edges before the measured transfers.
    #20 rst_n = 0;
    #20 rst_n = 1;
    wait (received == n);
    #20 $display("%0d %0d %0d %0d %b %b", sent, received, sum,
                 order_errors + w_errors + r_errors, empty, filled);
    $finish(0);
  end
  initial begin
    #1;
    #(20*n + 100) $fatal(1, "FIFO did not drain");
  end
endmodule
