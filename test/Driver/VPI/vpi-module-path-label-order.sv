// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=read --timing=min -O0 -emit-sim %s -o %t.min.mlir
// RUN: env TALOS_TEST_INPUT=%t.min.mlir TALOS_TEST_CORNER=min %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFLabelOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ -O3 -emit-sim %s -o %t.typ.mlir
// RUN: env TALOS_TEST_INPUT=%t.typ.mlir TALOS_TEST_CORNER=typ %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFLabelOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.max.mlir
// RUN: env TALOS_TEST_INPUT=%t.max.mlir TALOS_TEST_CORNER=max %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFLabelOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --execution-tier=native -O3 %s -o %t.native && %t.native
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --execution-tier=bytecode -O3 %s -o %t.bytecode && %t.bytecode

`timescale 1ns / 1ps
module label_leaf(input a, b, c, d, e, f, g, h, output y, z, u, v, w, q, o, s);
  specparam A = 3, B = (A == 3 ? 4 : A + 1), R = 1, E = 2, K = 4, L = 2;
  function automatic int unrelated();
    return 5;
  endfunction
  specparam M = unrelated();
  assign y = a;
  assign z = b;
  assign u = c;
  assign v = d;
  assign w = e;
  assign q = f;
  assign o = g;
  assign s = h;
  specify
    specparam PATHPULSE$d$v = (R, E), PATHPULSE$e$w = (R, E);
    specparam PATHPULSE$g$o = (L:3:4, 8);
    (a => y) = (A, 20, 10);
    (b => z) = (A:2:3);
    (c => u) = B;
    (d => v) = 10;
    (e => w) = 10;
    (f => q) = K;
    (g => o) = 12;
    (h => s) = (A, M);
  endspecify
endmodule

module top;
  logic pulse = 0;
  wire y, z, u, v, w, q, o, s;
  label_leaf dut(1'b0, 1'b0, 1'b0, pulse, pulse, 1'b0, 1'b0, 1'b0,
                 y, z, u, v, w, q, o, s);
  initial begin
    $sdf_annotate("Inputs/vpi-module-path-label-order.sdf", dut);
    $sdf_annotate("Inputs/vpi-module-path-label-followup.sdf", dut);
    #20 pulse = 1;
    #3 pulse = 0;
    #8;
    if (v !== 1'b0 || w !== 1'bx)
      $fatal(1, "expected LABEL-updated and SDF-overridden pulse limits");
    #3;
    if (w !== 1'b0) $fatal(1, "expected delayed trailing edge");
    $finish;
  end
endmodule
