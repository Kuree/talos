// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-other.sv %s -o %t.separate.mlir
// RUN: env TALOS_TEST_INPUT=%t.separate.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.SeparateCompilationUnits
// RUN: talos --std=1800-2023 --top=top --single-unit -DJOIN_UNITS --vpi=full -O3 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-other.sv %s -o %t.joined.mlir
// RUN: env TALOS_TEST_INPUT=%t.joined.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.JoinedCompilationUnit

import p::*;
`include "Inputs/compilation-unit-header.svh"

int same;
int items[2];
parameter int WHICH = 11;
typedef enum int {HERE = 1} Word;
class LocalClass;
  int property_value;
endclass
function int local_fn();
  return 1;
endfunction

module top;
  initial $finish;
endmodule
