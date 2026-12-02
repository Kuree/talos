// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-other.sv %s -o %t.separate.mlir
// RUN: env TALOS_TEST_INPUT=%t.separate.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.SeparateCompilationUnits
// RUN: talos --std=1800-2023 --top=top --single-unit -DJOIN_UNITS --vpi=full -O3 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-other.sv %s -o %t.joined.mlir
// RUN: env TALOS_TEST_INPUT=%t.joined.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.JoinedCompilationUnit
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode %S/Inputs/compilation-unit-other.sv %s -o %t.bytecode
// RUN: %t.bytecode
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native %S/Inputs/compilation-unit-other.sv %s -o %t.native
// RUN: %t.native

import p::*;
`include "Inputs/compilation-unit-header.svh"

int same;
int items[2];
parameter int WHICH = 11;
typedef enum int {HERE = 1} Word;
class LocalClass;
  int property_value;
  class Nested;
  endclass
endclass
function int local_fn(input int base, output int observed);
  static int count = 1;
  observed = count++;
  return base + observed;
endfunction

module top;
  second_scope other();
  initial begin
    int observed;
    if ($unit::local_fn(10, observed) != 11 || observed != 1) $fatal;
    if (other.call_unit_fn(200, observed) != 220 || observed != 20) $fatal;
    if ($unit::local_fn(10, observed) != 12 || observed != 2) $fatal;
    if (other.call_unit_fn(200, observed) != 221 || observed != 21) $fatal;
    $finish;
  end
endmodule
