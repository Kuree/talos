// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 4.4.2, 10.4.2, 30.4.3, 30.5: a direct procedural
// edge-sensitive specify path matures in the Active region, before same-slot
// nonblocking assignments commit.
// CHECK: seen 0
`timescale 1ns/1ps

module direct_cell(input wire t, d, output logic y);
  always @(posedge t) y = d;
  specify (posedge t => (y +: d)) = 2; endspecify
endmodule

module specify_edge_path_clocked_kernel_order;
  bit clk = 0, t = 0;
  int b = 0, seen = -1;
  wire y;

  direct_cell u1(t, 1'b1, y);

  always #5 clk = !clk;
  always @(posedge clk) b <= 1;
  initial #3 t = 1;
  initial @(posedge y) seen = b;

  initial begin
    #10 $display("seen %0d", seen);
    $finish(0);
  end
endmodule
