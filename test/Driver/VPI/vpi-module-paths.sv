// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathRelations
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim --mlir-print-debuginfo %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathRelations

`timescale 1ns/1ps
module leaf(input [3:0] bus, input a, b, en, clk, d,
            output [3:0] y, output z, q);
  assign y = bus;
  assign z = a ^ b;
  assign q = d;
  specparam TXT = string'("speed");
  specify
    specparam PATHPULSE$clk$q = (1, 2);
    specparam TC = 2, TR = 6, TF = 7.0;
    (bus[2:1] +=> y[2:1]) = (3, 4.0);
    if (en && b) (a, b *> z) = TC;
    ifnone (a, b *> z) = 1:2:3;
    (posedge clk *> (q -: d)) = (TR, TF, 7:8:9, 9, 10, 11);
  endspecify
endmodule

module top(input [3:0] bus, input a, b, en, clk, d);
  wire [3:0] y0, y1;
  wire z0, z1, q0, q1;
  leaf first(bus, a, b, en, clk, d, y0, z0, q0);
  leaf second(bus, a, b, en, clk, d, y1, z1, q1);
endmodule
