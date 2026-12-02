// RUN: talos --std=1800-2023 --top=top --vpi=read --timing=min -O0 -emit-sim %s -o %t.min.mlir
// RUN: env TALOS_TEST_INPUT=%t.min.mlir TALOS_TEST_CORNER=min %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.NegativeTimingCheckCorners
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ -DBLOCKED -O3 -emit-sim %s -o %t.typ.mlir && FileCheck %s --check-prefix=NO-DELAY --implicit-check-not=__talos_negative_timing_delay_ < %t.typ.mlir
// RUN: env TALOS_TEST_INPUT=%t.typ.mlir TALOS_TEST_CORNER=typ %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.NegativeTimingCheckCorners
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.max.mlir
// RUN: env TALOS_TEST_INPUT=%t.max.mlir TALOS_TEST_CORNER=max %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.NegativeTimingCheckCorners
// RUN: talos --std=1800-2023 --top=top --vpi=off --timing=max -DCHECK_SKEW -O3 --execution-tier=native %s -o %t.native && %t.native
// RUN: talos --std=1800-2023 --top=top --vpi=off --timing=max -DCHECK_SKEW -O3 --execution-tier=bytecode %s -o %t.bytecode && %t.bytecode
// NO-DELAY: simulation.design

`timescale 1ns/1ns
module top;
  logic a = 0, b = 0, skew_data = 0, skew_notifier = 0;
  logic r, q, x, y, uncertain, sample;
  specify
    $setuphold(posedge a, b, (-2:1:-2), 5);
    $setuphold(posedge b, a, (-2:1:5), (5:5:-2));
    $skew(posedge a, posedge skew_data, 2, skew_notifier);
`ifdef BLOCKED
    $recrem(posedge r, q, 1, 1);
    $setuphold(posedge x, y, (-2:1:1), 5);
    $period(posedge x, 10);
    $setuphold(posedge uncertain, sample,
               (((1 inside {1}) ? -2 : 0):1:1), 5);
    $period(posedge uncertain, 11);
`else
    $recrem(posedge r, q, (-1:1:3), (4:1:-1));
`endif
  endspecify
`ifdef BLOCKED
  initial $sdf_annotate("Inputs/vpi-negative-timing-check-corners.sdf");
`endif
`ifdef CHECK_SKEW
  initial begin
    #10 a = 1;
    #4 skew_data = 1;
    #1;
    if (skew_notifier !== 1'b1)
      $fatal(1, "skew must use the original reference event");
    $finish;
  end
`endif
endmodule
