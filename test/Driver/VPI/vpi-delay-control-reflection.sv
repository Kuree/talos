// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralDelayRelations
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralDelayRelations

module top;
  timeunit 1ns;
  timeprecision 1ps;
  int count_base, result;

  task automatic delays();
    #(count_base + 1) result = 4;
    result = #2ns 5;
    #1step;
    #(1:3:4) result = 7;
  endtask

  initial delays();
endmodule
