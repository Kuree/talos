// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Repeating the same assignment changes a NaN, but an integer with
// the same bits remains equal. Read only the written arm (7.3, 9.4.2).
module top;
  typedef union { longint i; real r; } U;
  U a, b, x, y;
  int integers, reals;
  always @(a.i) integers++;
  always @(b.r) reals++;
  initial begin
    #1 x.i = 64'h7ff8000000000005;
    y.r = $bitstoreal(x.i);
    a = x; b = y;
    #1 a = x; b = y;
    #1 $display("%0d %0d", integers, reals);
  end
endmodule
// CHECK: 1 2
