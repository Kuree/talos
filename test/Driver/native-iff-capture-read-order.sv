// RUN: talos -O3 %s -o %t.1 && %t.1 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2 && %t.2 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.3 && %t.3 | FileCheck %s
// RUN: talos -O0 %s -o %t.4 && %t.4 | FileCheck %s

// The first event control reads the automatic k in its iff. The process then
// reads q and r at later edges of clk, in the Active region, before the NBA
// region of the same time slot updates them (IEEE 1800-2023 4.4.2.4, 9.4.2.3,
// 10.4.2): the edge at 15 shows the values of one update, the edge at 25 those
// of two.
module top;
  bit clk, tick;
  int d = 1, q, r, s;
  always
    #5 clk = ~clk;
  always @(posedge clk)
    tick <= ~tick;
  always @(posedge clk)
    q <= q + 1;
  always @(posedge clk)
    r <= r + 3;
  always @(posedge clk)
    s <= s ^ d;
  always @(posedge clk) begin
    #0;
    d = d + 1;
  end
  initial begin
    begin
      automatic int k = 9;
      fork
        #2 k = 2;
      join_none
      @(posedge clk iff(clk != k));
    end
    @(tick);
    @(posedge clk);
    // CHECK: 15 1 3
    $display("%0t %0d %0d", $time, q, r);
    @(tick);
    @(posedge clk);
    // CHECK-NEXT: 25 2 6
    $display("%0t %0d %0d", $time, q, r);
    $finish(0);
  end
endmodule
