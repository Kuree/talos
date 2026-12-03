// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-imports-other.sv %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitImportsRead
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim --mlir-print-debuginfo %S/Inputs/compilation-unit-imports-other.sv %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitImportsWritable
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang %S/Inputs/compilation-unit-imports-other.sv %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitImportsRead

import import_origin::*;
import import_origin::shared, import_origin::unused_explicit;
import import_origin::shared;
import import_origin::READY, import_origin::ANON_READY;
status_t local_status = READY;
payload_t unused_net;
int local_global;

package import_consumer;
  import import_origin::*;
  import import_facade::*;
  import import_origin::shared, import_origin::unused_explicit;
  import import_origin::READY;
  typedef status_t local_status_t;
  local_status_t local_status = READY;
  function int read_imports();
    return shared + ANON_READY + OTHER + from_origin() +
           import_origin::qualified_only;
  endfunction
endpackage

package import_named_export;
  export import_origin::wire_value;
  import import_origin::*;
endpackage

package import_unused;
  import import_origin::unused_explicit;
  import import_facade::*;
  export *::*;
  int unrelated;
endpackage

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
