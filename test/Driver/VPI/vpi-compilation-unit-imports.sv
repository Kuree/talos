// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-imports-other.sv %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitImportsRead
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-imports-other.sv %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitImportsWritable

import import_origin::*;
import import_origin::shared, import_origin::unused_explicit;
import import_origin::shared;
import import_origin::READY, import_origin::ANON_READY;
status_t local_status = READY;
payload_t unused_net;
int local_global;

interface owner_intf;
  nettype int LocalNet;
  task local_subroutine(); endtask
endinterface

program owner_prog;
  nettype int LocalNet;
  task local_subroutine(); endtask
endprogram

module top;
  nettype int LocalNet;
  task local_subroutine(); endtask
  owner_intf io();
  owner_prog pr();
  wire [1:0] from_package = wire_value;
  initial begin
    local_global = shared + ANON_READY + import_origin::qualified_only;
    $finish;
  end
endmodule
