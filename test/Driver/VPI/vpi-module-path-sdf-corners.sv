// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=read --timing=min -O0 -emit-sim --mlir-print-debuginfo %s -o %t.min.mlir
// RUN: env TALOS_TEST_INPUT=%t.min.mlir TALOS_TEST_CORNER=min %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFDelayCorners
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ -O3 -emit-sim --mlir-print-debuginfo %s -o %t.typ.mlir
// RUN: env TALOS_TEST_INPUT=%t.typ.mlir TALOS_TEST_CORNER=typ %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFDelayCorners
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim --mlir-print-debuginfo %s -o %t.max.mlir
// RUN: env TALOS_TEST_INPUT=%t.max.mlir TALOS_TEST_CORNER=max %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFDelayCorners

`timescale 1ns/1ps
module sdf_corner_leaf(input a, b, c, d, output y, z, w, v);
  assign y = a;
  assign z = b;
  assign w = c;
  assign v = d;
  specify
    specparam T = (2:4:6);
    specparam U = 1, V = U + 1;
    (a => y) = (T + 1, 10:20:30);
    (b => z) = (T + 1, 20:30:40);
    (c => w) = (2:3:4);
    (d => v) = (8'(V));
  endspecify
endmodule

module top(input a, b, c, d, output [2:0] y, z, w, v);
  sdf_corner_leaf follow(a, b, c, d, y[0], z[0], w[0], v[0]);
  sdf_corner_leaf pinned_min(a, b, c, d, y[1], z[1], w[1], v[1]);
  sdf_corner_leaf pinned_typ(a, b, c, d, y[2], z[2], w[2], v[2]);
  initial begin
    $sdf_annotate("Inputs/vpi-module-path-sdf-corners.sdf", follow);
    $sdf_annotate("Inputs/vpi-module-path-sdf-corners.sdf", pinned_min,
                  "", "", "MINIMUM");
    $sdf_annotate("Inputs/vpi-module-path-sdf-corners.sdf", pinned_typ,
                  "", "", "TYPICAL");
  end
endmodule
