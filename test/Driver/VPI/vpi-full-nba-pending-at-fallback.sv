// RUN: talos --vpi=full -O0 %s -o %t.x
// RUN: %t.x | FileCheck %s
// RUN: talos --vpi=full -O3 %s -o %t.x
// RUN: %t.x | FileCheck %s

// At time 2, the clocked blocks have assigned their variables when the two
// always_comb blocks that wake each other make the design leave the generated
// schedule. The assignments still take place, after the reads of the Inactive
// region and in order with one that follows (IEEE 1800-2023 4.4.2.3, 4.4.2.4,
// 4.6(b), 10.4.2). They were lost.
module top;
  bit s, go, x, q, u, v, seen, clk;
  always_comb begin
    x = 0;
    if (s) x = 1;
    u = q ^ go;
  end
  always_comb begin
    q = 0;
    if (s) q = 1;
    v = x;
    seen = go;
  end
  int n;
  bit a;
  logic [3:0] list[4];
  logic [199:0] wide = 200'h5 << 80;
  int early = -1, last;
  always #2 clk = ~clk;
  always @(posedge clk) begin
    n++;
    a <= 1;
    list[n] <= 4'b1x0z;
    wide[7:0] <= 8'h42;
    wide[199:192] <= 8'hz3;
  end
  always @(posedge clk) last <= last + 2;
  logic [199:0] both = 0;
  always @(posedge clk) both <= {8'h1, 184'h0, 8'h1};
  initial begin
    #2 go = 1;
    #0 early = a;
    #1;
    // CHECK: a=1 early=0 last=2 n=1
    $display("a=%b early=%0d last=%0d n=%0d", a, early, last, n);
    // CHECK-NEXT: list=1x0z wide=z3000000000000000000000000000500000000000000000042
    $display("list=%b wide=%h", list[1], wide);
    // CHECK-NEXT: both=01000000000000000000000000000000000000000000000001
    $display("both=%h", both);
    $finish(0);
  end
endmodule
