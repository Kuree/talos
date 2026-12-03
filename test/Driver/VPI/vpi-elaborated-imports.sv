// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ElaboratedImportsRead
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 -emit-sim %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ElaboratedImportsWritable
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ElaboratedImportsRead
// RUN: talos --std=1800-2023 --top=top --vpi=off -O0 -emit-sim %s | FileCheck %s --check-prefix=OFF

// Without VPI no scope reflects a vpiImport (726) relation.
// OFF: simulation.design @design
// OFF-NOT: selector 726

// Uninstantiated uses (a disabled generate block, an instance whose generate
// branch is off) are pinned in Import/vpi-imports-uninstantiated-slang-xfail.sv.

package unit_origin;
  parameter int UNIT_WIDTH = 3;
endpackage
import unit_origin::*;

package leaf_origin;
  parameter int HEADER_WIDTH = 4;
  parameter int ACTIVE_WIDTH = 7;
  parameter int EXPLICIT_ACTIVE = 12;
  parameter int QUALIFIED_ONLY = 11;
  parameter int UNUSED = 13;
endpackage

package local_origin;
  parameter int GENERATE_WIDTH = 8;
  parameter int IFACE_WIDTH = 9;
  parameter int PROGRAM_WIDTH = 10;
  int callee_value = 42;
  nettype logic [1:0] signal_t;
endpackage

package routine_origin;
  int routine_value = 1;
endpackage

package implicit_origin;
  int incoming = 31;
  int wildcard_only = 37;
endpackage

package pattern_origin;
  typedef logic [3:0] nibble_t;
  typedef logic [7:0] shadow_t;
  localparam type byte_key_t = logic [7:0];
endpackage

module sink(input int incoming);
endmodule

module wildcard_sink(input int wildcard_only);
endmodule

module leaf import leaf_origin::*;
    import leaf_origin::EXPLICIT_ACTIVE, leaf_origin::QUALIFIED_ONLY;
    #(parameter bit USE = 0, parameter int WIDTH = HEADER_WIDTH)
    (output wire [WIDTH-1:0] pin);
  assign pin = '0;
  wire [UNIT_WIDTH-1:0] unit_data = '0;
  if (USE) begin : active
    import local_origin::*;
    import implicit_origin::*;
    import implicit_origin::wildcard_only;
    import pattern_origin::nibble_t, pattern_origin::shadow_t;
    import pattern_origin::byte_key_t;
    typedef struct packed { pattern_origin::nibble_t field; } shape_t;
    shape_t shape = '{nibble_t:4'h3};
    typedef struct packed { logic [7:0] shadow_t; } collision_t;
    collision_t collision = '{shadow_t:8'h42};
    typedef struct packed { pattern_origin::byte_key_t field; } keyed_t;
    keyed_t using_type_parameter = '{byte_key_t:8'h2};
    sink connected(.incoming);
    sink by_wildcard(.*);
    wildcard_sink distinct_wildcard(.*);
    wire [ACTIVE_WIDTH-1:0] conditional_value = '0;
    wire [EXPLICIT_ACTIVE-1:0] explicit_value = '0;
    wire [GENERATE_WIDTH-1:0] generated_value = '0;
    function automatic int routine();
      import routine_origin::routine_value;
      return callee_value + routine_value + leaf_origin::QUALIFIED_ONLY;
    endfunction
    int result;
    initial result = routine();
  end
endmodule

interface endpoint import local_origin::*; (input signal_t flag);
  wire [IFACE_WIDTH-1:0] data = '0;
endinterface

program worker;
  import local_origin::*;
  int data = PROGRAM_WIDTH;
endprogram

module top;
  import local_origin::signal_t;
  signal_t flag;
  leaf #(1) used(.pin());
  leaf #(1) clone(.pin());
  endpoint iface(.flag(flag));
  worker prog();
endmodule
