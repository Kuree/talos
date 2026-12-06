// RUN: talos --vpi=off -O1 -emit-sim %s -o - | FileCheck %s --check-prefix=KERNEL
// RUN: talos --vpi=off -O1 %s -o %t.exe
// RUN: %t.exe > %t.out
// RUN: FileCheck %s < %t.out

// Two continuous assignments of unpacked arrays form one region kernel that
// watches whole arrays, not packed scalars (KERNEL). Every wake evaluates both
// assignments in order against the current values, and only a changed value
// is assigned (IEEE 1800-2023 10.3.2, lrm-2023.txt:15880), so c follows each
// element write to a. The bytecode twin
// (continuous-unpacked-cohort-bytecode.test) expects the same output.
// KERNEL: simulation.func private @__talos_region_kernel_
// KERNEL: simulation.suspend.any {{.*}} : !simulation.ref<!simulation.unpacked_array<
// CHECK: 0 c=00 00
// CHECK-NEXT: 10 c=12 00
// CHECK-NEXT: 20 c=12 34

`timescale 1ns / 1ns
module top;
  logic [7:0] a [2] = '{8'h00, 8'h00};
  wire [7:0] b [2];
  wire [7:0] c [2];
  assign b = a;
  assign c = b;
  always @(c[0] or c[1]) $display("%0t c=%h %h", $time, c[0], c[1]);
  initial begin
    #10 a[0] = 8'h12;
    #10 a[1] = 8'h34;
    #10 $finish;
  end
endmodule
