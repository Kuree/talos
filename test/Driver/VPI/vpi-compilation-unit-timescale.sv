// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-sim %s -o %t.default.mlir
// RUN: env TALOS_TEST_INPUT=%t.default.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitTimeScale
// RUN: talos --std=1800-2023 --top=top --vpi=read -DEXPLICIT_UNIT_TIME -emit-sim %s -o %t.explicit.mlir
// RUN: env TALOS_TEST_INPUT=%t.explicit.mlir TALOS_TEST_EXPLICIT_UNIT_TIME=1 %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitTimeScale

`ifdef EXPLICIT_UNIT_TIME
timeunit 100ns / 1fs;
`endif

module leaf;
  timeunit 10ns / 10ps;
endmodule

interface bus;
  timeunit 1ns / 1ps;
endinterface

module top;
  timeunit 10ns / 100ps;
  leaf child();
  bus finer_interface();
endmodule
