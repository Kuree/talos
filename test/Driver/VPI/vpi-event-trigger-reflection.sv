// RUN: talos --std=1800-2023 --top=top --vpi=read -Wno-index-oob -O0 -emit-sim %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.EventTriggerRelations
// RUN: talos --std=1800-2023 --top=top --vpi=full -Wno-index-oob -O3 -emit-sim %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.EventTriggerRelations
// RUN: talos --std=1800-2023 --top=top --vpi=read --two-state -Wno-index-oob -O0 -emit-sim %s -o %t.twostate.mlir
// RUN: env TALOS_TEST_INPUT=%t.twostate.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.EventTriggerRelations

module child;
  event remote;
  event many[-2:1][3:4];
endmodule

module top;
  child target(), other();
  event original;
  event aliased = original;
  event ready;
  event many[3:-1];
  localparam int Offset = 2;

  task automatic trigger_events();
    -> aliased;
    ->> #1 target.remote;
    ->> ready;
    -> many[2];
    ->> #1 target.many[-Offset + 1][4];
    -> many[1'bx];
    -> many[64'hffff_ffff_ffff_ffff];
  endtask

  initial trigger_events();
endmodule
