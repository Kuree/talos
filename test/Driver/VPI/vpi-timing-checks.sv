// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckRelations
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max --no-negative-timing-checks -O3 -emit-sim --mlir-print-debuginfo %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckRelations
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=read --timing=typ -DANNOTATED -O0 -emit-sim --mlir-print-debuginfo %s -o %t.annotated.mlir
// RUN: env TALOS_TEST_INPUT=%t.annotated.mlir TALOS_TEST_VPI=read TALOS_TEST_ANNOTATED=1 %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckRelations
// RUN: talos --std=1800-2023 --top=top --vpi=read -DREPAIR -O0 -emit-sim --mlir-print-debuginfo %s -o %t.repair.mlir
// RUN: env TALOS_TEST_INPUT=%t.repair.mlir TALOS_TEST_VPI=read TALOS_TEST_REPAIRED=1 %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.TimingCheckRelations

module top;
  timeunit 1ns;
  timeprecision 1ps;
  logic clk, d, en, nclk, nd, noclk, nod, ntf;
`ifdef ANNOTATED
  initial $sdf_annotate("Inputs/vpi-timing-checks.sdf");
`endif
  specify
    $setup(d, posedge clk, (2:3:4), ntf);
    $hold(edge [01, x1] clk, d &&& en, 5);
    $period(negedge clk, (-1:6:6));
    $width(posedge clk, 7, 1, ntf);
    $width(negedge clk, 8);
    $setuphold(posedge nclk, nd, -0.25, 2.0, , 1'b0, 1'b1);
    $nochange(posedge noclk, nod, (-3:-2:-1), (0:1:2));
`ifdef REPAIR
    $setuphold(posedge nd, nclk, -0.5, 2.5);
`endif
    $timeskew(posedge clk, posedge d, (3 inside {[1:5]}), ntf, 1, 0);
  endspecify
endmodule
