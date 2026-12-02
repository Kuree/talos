// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.RealArithmeticDelays
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.RealArithmeticDelays

module top;
  timeunit 1ns;
  timeprecision 100ps;
  real amount, value;
  realtime other;
  logic signed [3:0] bits;
  logic clk;

  clocking sample @(posedge clk);
    default input #(1.0 + 0.5);
    input clk;
  endclocking
  sequence real_match;
    int local_value;
    (amount + 0.5, local_value = 1);
  endsequence
  task automatic add_delay(); #(amount + 0.5); endtask
  task automatic product_delay(); #((amount - other) * -2.5); endtask
  task automatic ratio_delay(); #(other / 2); endtask
  task automatic power_delay(); #(other ** 2); endtask
  task automatic zero_delay(); #(-0.0); endtask
  task automatic plus_delay(); #(+amount); endtask
  task automatic mixed_delay(); #(amount + bits); endtask
  task automatic phased_delay(); #(amount + (1:2.5:3)); endtask
  task automatic assignment_value(); value = amount + other; endtask

  initial if ($test$plusargs("execute")) begin
    add_delay();
    product_delay();
    ratio_delay();
    power_delay();
    zero_delay();
    plus_delay();
    mixed_delay();
    phased_delay();
    assignment_value();
  end
endmodule
