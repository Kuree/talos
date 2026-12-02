// RUN: talos --std=1800-2023 --top=top --vpi=read --timing=min --pulse-reject-percent=50 --pulse-error-percent=75 -O0 -emit-sim --mlir-print-debuginfo %s -o %t.min.mlir
// RUN: env TALOS_TEST_INPUT=%t.min.mlir TALOS_TEST_CORNER=min %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathDelayCorners
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=typ --pulse-reject-percent=50 --pulse-error-percent=75 -O3 -emit-sim --mlir-print-debuginfo %s -o %t.typ.mlir
// RUN: env TALOS_TEST_INPUT=%t.typ.mlir TALOS_TEST_CORNER=typ %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathDelayCorners
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max --pulse-reject-percent=50 --pulse-error-percent=75 -O3 -emit-sim --mlir-print-debuginfo %s -o %t.max.mlir
// RUN: env TALOS_TEST_INPUT=%t.max.mlir TALOS_TEST_CORNER=max %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathDelayCorners

`timescale 1ns/1ps
module top(input a, output y, z, mixed);
  assign y = a;
  assign z = a;
  assign mixed = a;
  specparam BASE = (1:2:3);
  // Each initializer has two references to the previous declaration.
  specparam Z0 = 0;
  specparam Z1 = Z0 + Z0;
  specparam Z2 = Z1 + Z1;
  specparam Z3 = Z2 + Z2;
  specparam Z4 = Z3 + Z3;
  specparam Z5 = Z4 + Z4;
  specparam Z6 = Z5 + Z5;
  specparam Z7 = Z6 + Z6;
  specparam Z8 = Z7 + Z7;
  specparam Z9 = Z8 + Z8;
  specparam Z10 = Z9 + Z9;
  specparam Z11 = Z10 + Z10;
  specparam Z12 = Z11 + Z11;
  specparam Z13 = Z12 + Z12;
  specparam Z14 = Z13 + Z13;
  specparam Z15 = Z14 + Z14;
  specparam Z16 = Z15 + Z15;
  specparam Z17 = Z16 + Z16;
  specparam Z18 = Z17 + Z17;
  specparam Z19 = Z18 + Z18;
  specparam Z20 = Z19 + Z19;
  specparam Z21 = Z20 + Z20;
  specparam Z22 = Z21 + Z21;
  specparam Z23 = Z22 + Z22;
  specparam Z24 = Z23 + Z23;
  specparam Z25 = Z24 + Z24;
  specparam Z26 = Z25 + Z25;
  specparam Z27 = Z26 + Z26;
  specparam Z28 = Z27 + Z27;
  specparam Z29 = Z28 + Z28;
  specparam Z30 = Z29 + Z29;
  specify
    (a => y) = (BASE + (2:3:4), 10);
    (a => z) = (-(Z30 + 1):0:2);
    (a => mixed) = ((8'(300):300:400) >> 1);
  endspecify
endmodule
