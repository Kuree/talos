// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim --mlir-print-debuginfo %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFDelays

`timescale 1ns/1ps
module sdf_path_leaf(input a, output y);
  assign y = a;
  specify
    specparam T = 1;
    (a => y) = (T, T + 1);
  endspecify
endmodule

`timescale 10ns/1ps
module top(input a, output y);
  sdf_path_leaf dut(a, y);
  initial $sdf_annotate("Inputs/vpi-module-path-delays.sdf");
endmodule
