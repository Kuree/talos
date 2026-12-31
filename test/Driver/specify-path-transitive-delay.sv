// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The distributed delay is measured from the same input as the path
// delay (30.6). The longer chain is already past the path deadline.
module chain #(parameter D=3) (input wire a, output wire y);
  wire w;
  buf #2 (w, a);
  buf #D (y, w);
  specify (a => y) = 7; endspecify
endmodule
module top;
  bit a;
  wire y, z;
  chain fast(a,y);
  chain #(8) slow(a,z);
  initial #20 a=1;
  always @(fast.w) if ($time>14) $display("%0d w=%b",$time,fast.w);
  always @(y) if ($time>14) $display("%0d y=%b",$time,y);
  always @(z) if ($time>14) $display("%0d z=%b",$time,z);
endmodule
// CHECK: 22 w=1
// CHECK-NEXT: 27 y=1
// CHECK-NEXT: 30 z=1
