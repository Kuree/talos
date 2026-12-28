// RUN: %talos -O3 --vpi=off --compile-threads=1 --mlir-timing %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=PLAN < %t.log
// RUN: %t | FileCheck %s

// The port m repeats r[1] in its bits 1 and 2, and only m[2] is driven there.
// So r has two drivers, and the condition sees the state between their updates
// (IEEE 1800-2023 16.12, 23.3.3.7). The runtime keeps its own state image.
// PLAN: forwarded=0
// CHECK: F 4
module d(inout wire [2:0] m, output wire a, input wire s);
  assign a = s;
  assign m[2] = s;
endmodule
module top;
  bit c, s;
  wire [1:0] r;
  int f;
  d u({r[1], r}, r[0], s);
  assert property (@(posedge c) disable iff (r[1] != r[0]) 1 |=> 0) else f++;
  always #5 c = !c;
  initial begin
    #8 s = 1;
    #3 s = 0;
  end
  initial #58 begin
    $display("F %0d", f);
    $finish(0);
  end
endmodule
