// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=read --timing=min -O0 -emit-sim %s -o %t.min.mlir
// RUN: env TALOS_TEST_INPUT=%t.min.mlir TALOS_TEST_CORNER=min %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckSDFOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ -O3 -emit-sim %s -o %t.typ.mlir
// RUN: env TALOS_TEST_INPUT=%t.typ.mlir TALOS_TEST_CORNER=typ %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckSDFOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.max.mlir
// RUN: env TALOS_TEST_INPUT=%t.max.mlir TALOS_TEST_CORNER=max %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckSDFOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=off --timing=typ -O3 --execution-tier=native %s -o %t.native && %t.native
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=off --timing=typ -O3 --execution-tier=bytecode %s -o %t.bytecode && %t.bytecode

`timescale 1ns/1ps
module order_cell(input c1, d1, c2, d2, wave, pclk,
                  output reg violation = 0);
  specparam A = (1:2:3), B = A + 1, HOLD_LIMIT = (100:200:300), G = 1;
  specify
    $setuphold(posedge c1, d1, B + 1, HOLD_LIMIT);
    $setuphold(posedge c2, d2, (2:4:6), (3:5:7));
    $width(posedge wave, A + 7, G, violation);
    $period(posedge pclk, (1 inside {1}));
  endspecify
endmodule

module overridden_cell #(parameter K = 1)(input clk, d);
  specparam A = 3, LIMIT = A + K + (3 inside {[1:5]});
  specify
    $setup(d, posedge clk, LIMIT);
  endspecify
endmodule

module top;
  logic c1 = 0, d1 = 0, c2 = 0, d2 = 0, wave = 0, pclk = 0;
  wire violation;
  order_cell dut(c1, d1, c2, d2, wave, pclk, violation);
  overridden_cell #(.K(7)) param_case(c1, d1);
  initial begin
    $sdf_annotate("Inputs/vpi-timing-check-sdf-order.sdf", dut);
    $sdf_annotate("Inputs/vpi-timing-check-sdf-pinned.sdf", , "", "", "MINIMUM");
    #10 wave = 1;
    #2 wave = 0;
    #1;
    if (violation !== 1'b0)
      $fatal(1, "annotated pulse-width threshold must suppress the short pulse");
    #1 wave = 1;
    #6 wave = 0;
    #1;
    if (violation !== 1'b1)
      $fatal(1, "later LABEL must restore the pulse-width limit");
    $finish;
  end
endmodule
