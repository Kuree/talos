// RUN: %talos -O3 --vpi=off --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O0 %s -o %t.O0
// RUN: %t.O0 | FileCheck %s
// RUN: %talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Each disable iff reads a net that a port connects to the net that is driven.
// The two are one simulated net (IEEE 1800-2023 23.3.3.7) and change together,
// so the condition is evaluated on the state itself: `same` never sees them
// differ. `copies` reads two nets with a driver each. They differ at every
// change of `s[3]`, whichever comes first, which disables the attempt
// (4.6, 9.4.2, 16.12).
// PLAN: talos eval assertion inputs: roots=5 forwarded=1
// CHECK: chain=4 same=8 v1=7 v2=7 copies=4 all=8
module leaf(input logic clk, input wire rst, output int f);
  bit low;
  assert property (@(posedge clk) disable iff (rst) 1 |=> low) else f++;
endmodule
module pair(input logic clk, input wire a, input wire b, output int f);
  bit low;
  assert property (@(posedge clk) disable iff (a !== b) 1 |=> low) else f++;
endmodule
module mid(input logic clk, input wire r, input wire a, input wire b,
           output int f, output int g, output int h);
  leaf l(clk, r, f);
  pair p(clk, r, r, g);
  pair c(clk, a, b, h);
endmodule
module top;
  bit clk, low;
  bit [3:0] s;
  int chain, same, v1, v2, copies, all;
  wire r = s[3];
  wire [3:0] v = s;
  wire w0 = s[3];
  wire w1 = s[3];
  mid m(clk, r, w0, w1, chain, same, copies);
  leaf l1(clk, v[1], v1);
  leaf l2(clk, v[2], v2);
  always #5 clk = !clk;
  assert property (@(posedge clk) 1 |=> low) else all++;
  initial begin
    #20 s[3] = 1; #1 s[3] = 0;
    #1 s[1] = 1; #1 s[1] = 0;
    #7 s[0] = 1; #1 s[0] = 0;
    #11 s[3] = 1; #1 s[3] = 0; s[2] = 1;
    #1 s[2] = 0;
    #17 s[3] = 1;
    #6 s[3] = 0;
    #24 $display("chain=%0d same=%0d v1=%0d v2=%0d copies=%0d all=%0d",
                 chain, same, v1, v2, copies, all);
    $finish(0);
  end
endmodule
