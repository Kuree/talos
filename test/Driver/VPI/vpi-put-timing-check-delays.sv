// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.PutTimingCheckDelays
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.PutTimingCheckDelays
// RUN: %target_clang %target_pic -c %S/Inputs/vpi-put-timing-check-delays.c -I%resource_dir/include -o %t.probe.o
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max -DRUN_ACTOR -O3 --execution-tier=native %s %t.probe.o -o %t.native && %t.native
// RUN: talos --std=1800-2023 --top=top --vpi=full --timing=max -DRUN_ACTOR -O3 --execution-tier=bytecode %s %t.probe.o -o %t.bytecode && %t.bytecode

module check_cell(input wave, clock, data,
                  output reg violated = 0, held = 0);
  timeunit 1ns;
  timeprecision 100ps;
  specify
    $width(posedge wave, 2, 1, violated);
    $setuphold(posedge clock, data, 2, 3, held);
  endspecify
endmodule

module top;
  timeunit 1ns;
  timeprecision 1ps;
  logic wave = 0, clock = 0, data = 0;
  wire left_violation, right_violation;
  wire left_hold, right_hold;
  check_cell left(wave, clock, data, left_violation, left_hold);
  check_cell right(wave, clock, data, right_violation, right_hold);
`ifdef RUN_ACTOR
  import "DPI-C" context function int change_left_limits();
  initial begin
    #10;
    wave = 1;
    clock = 1;
    #1;
    if (change_left_limits() != 0)
      $fatal(1, "could not replace the left timing limits");
    #5;
    wave = 0;
    data = 1;
    #1;
    if ({left_violation, left_hold, right_violation, right_hold} !== 4'b1100)
      $fatal(1, "the new selected limits must affect only the left checks");
    $finish;
  end
`endif
endmodule
