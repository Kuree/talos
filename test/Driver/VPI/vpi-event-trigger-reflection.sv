// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.EventTriggerRelations
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.opt.mlir
// RUN: env TALOS_TEST_INPUT=%t.opt.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.EventTriggerRelations

module child;
  event remote;
endmodule

module top;
  child target();
  event original;
  event aliased = original;
  event ready;

  task automatic trigger_events();
    -> aliased;
    ->> #1 target.remote;
    ->> ready;
  endtask

  initial trigger_events();
endmodule
