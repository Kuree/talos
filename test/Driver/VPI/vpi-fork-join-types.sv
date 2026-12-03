// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ForkJoinTypes
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ForkJoinTypes

module top;
  int sink;
  task run();
    fork : all_named
      sink = 1;
    join
    fork
      sink = 2;
    join_any
    fork : none_named
      sink = 3;
    join_none
    fork
      sink = 4;
    join
    fork : any_named
      sink = 5;
    join_any
    fork
      sink = 6;
    join_none
    begin
      sink = 7;
    end
  endtask
  initial run();
endmodule
