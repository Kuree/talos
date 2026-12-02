// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralDelayRelations
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ProceduralDelayRelations

module fine_precision;
  timeunit 1ns;
  timeprecision 1ps;
endmodule

module top;
  timeunit 1ns;
  timeprecision 100ps;
  fine_precision fine();
  logic signed [31:0] count_base;
  int result;
  real real_delay;

  task automatic delays();
    #(count_base + 1) result = 4;
    result = #2.75ns 5;
    #((2.50));
    #1step;
    #((15_0e-2):3:(4.5ns)) result = 7;
    #((1:3:4) + (2:4:7)) result = 8;
    #(real_delay);
  endtask

  task automatic numeric_edge_cases();
    #(1:025E-1:4ns);
    #(64'd4294967296:1:2);
    #(1:3:-1);
    #((32'shfffffffe : 32'd3 : 32'd4) >>> 1);
  endtask

  initial begin
    delays();
    numeric_edge_cases();
  end
endmodule
