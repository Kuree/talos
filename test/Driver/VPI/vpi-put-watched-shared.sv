// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-watched-shared.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_VERIFY_SHARED_PUTS=1 %t +drive 2> %t.diag | FileCheck %s --check-prefix=DRIVE
// RUN: FileCheck %s --check-prefix=SHARED --allow-empty < %t.diag
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 TALOS_RT_VERIFY_SHARED_PUTS=1 %t +remove 2> %t.diag | FileCheck %s --check-prefix=REMOVE
// RUN: FileCheck %s --check-prefix=SHARED --allow-empty < %t.diag

// The client drives the clock and the data in one callback and watches both,
// and with +remove it removes the watch of top.in between two writes of it.
// Each change reaches the callbacks that watch it (IEEE 1800-2023 38.34,
// 38.36.1, lrm-2023.txt:73563-73565,74042-74048), and no write separates the
// state image of the runtime from the one generated code uses. The checking
// mode compares that image with the published values. The bytecode twin checks
// the same sequence.
// DRIVE: 0 clk=0
// DRIVE-NEXT: 0 in=0
// DRIVE-NEXT: 0 q=0
// DRIVE-NEXT: 0 y=1
// DRIVE-NEXT: 5 clk=1
// DRIVE-NEXT: 5 q=1
// DRIVE-NEXT: 10 clk=0
// DRIVE-NEXT: 10 in=20
// DRIVE-NEXT: 10 y=21
// DRIVE-NEXT: 15 clk=1
// DRIVE-NEXT: 15 q=21
// DRIVE-NEXT: 20 clk=0
// DRIVE-NEXT: 20 in=40
// DRIVE-NEXT: 20 y=41
// DRIVE-NEXT: 25 clk=1
// DRIVE-NEXT: 25 q=41
// DRIVE-NEXT: 30 clk=0
// DRIVE-NEXT: 30 in=60
// DRIVE-NEXT: 30 y=61
// DRIVE-NEXT: done 41

// REMOVE: 0 clk=0
// REMOVE-NEXT: 0 in=0
// REMOVE-NEXT: 0 q=0
// REMOVE-NEXT: 0 y=1
// REMOVE-NEXT: 5 clk=1
// REMOVE-NEXT: 5 q=1
// REMOVE-NEXT: 10 clk=0
// REMOVE-NEXT: 10 in=20
// REMOVE-NEXT: 10 y=21
// REMOVE-NEXT: 15 clk=1
// REMOVE-NEXT: 15 q=21
// REMOVE-NEXT: 20 clk=0
// REMOVE-NEXT: 20 y=100
// REMOVE-NEXT: 25 clk=1
// REMOVE-NEXT: 25 q=100
// REMOVE-NEXT: 30 clk=0
// REMOVE-NEXT: 30 y=61
// REMOVE-NEXT: done 100

// SHARED-NOT: talos-vpi-sharing-revoked

module child(input wire [7:0] a, output wire [7:0] y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a + 1;
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  logic clk = 0;
  logic [7:0] in = 0, q = 0;
  wire [7:0] y;
  child c(in, y);
  always @(posedge clk) q <= y;
  initial #32 $finish;
  final $display("done %0d", q);
endmodule
