// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-while-watching.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// Writes to top.in keep one state image while a callback watches top.y,
// which is computed from top.in. Only the write that follows a
// watch of top.in itself separates the images. No process runs between the
// two writes at 25 (IEEE 1800-2023 38.34, 38.36.1, lrm-2023.txt:73563-73565,
// 74042-74048). The bytecode twin checks the same sequence.
// CHECK: y=1 at 0
// CHECK-NEXT: y=11 at 5
// CHECK-NEXT: y=21 at 15
// CHECK-NEXT: in=40 at 25
// CHECK-NEXT: y=41 at 25
// CHECK-NEXT: done 21

// DIAG-NOT: talos-vpi-sharing-revoked
// DIAG: talos-vpi-sharing-revoked time=25 shared-before=1
// DIAG-NOT: talos-vpi-sharing-revoked

module child(input wire [7:0] a, output wire [7:0] y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a + 1;
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  bit [7:0] in, q;
  wire [7:0] y;
  child c(in, y);
  always #5 clk = !clk;
  always @(posedge clk) q <= y;
  initial #32 $finish;
  final $display("done %0d", q);
endmodule
