// XFAIL: *
// RUN: %talos --std=1800-2023 --top=top --vpi=read -emit-slang %s -o - | FileCheck %s

// IEEE 1800-2023 37.12 detail 4: vpiImport returns "only objects actually
// referenced through the import". Slang v12.2 keys explicit import uses by
// source syntax (Compilation::isReferenced), so every instance of a module
// shares them, and Scope::getWildcardImportData() records each name a wildcard
// import binds, including names bound in uninstantiated generate blocks
// (source/ast/Lookup.cpp, wildcard import lookup). No public API tells which
// uses elaboration keeps (tmp/slang-upstream/ISSUES.md row 4).

package unit_origin;
  parameter int UNIT_WIDTH = 3;
  parameter int INACTIVE_WIDTH = 6;
endpackage
import unit_origin::*;

package leaf_origin;
  parameter int HEADER_WIDTH = 4;
  parameter int ACTIVE_WIDTH = 7;
  parameter int EXPLICIT_ACTIVE = 12;
endpackage

module leaf import leaf_origin::*; import leaf_origin::EXPLICIT_ACTIVE;
    #(parameter bit USE = 0, parameter int WIDTH = HEADER_WIDTH);
  wire [UNIT_WIDTH-1:0] unit_data = '0;
  if (USE) begin : active
    wire [ACTIVE_WIDTH-1:0] conditional_value = '0;
    wire [EXPLICIT_ACTIVE-1:0] explicit_value = '0;
  end
endmodule

module top;
  if (0) begin : inactive
    wire [INACTIVE_WIDTH-1:0] ignored_wire = '0;
  end
  leaf #(1) used();
  leaf #(0) unused();
endmodule

// Only the instantiated reference in top.used imports UNIT_WIDTH; the
// generate block that names INACTIVE_WIDTH is not instantiated.
// CHECK: hierarchical_name = "$unit"{{.*}}vpi_scope_imports = [@{{[^],]*}}.UNIT_WIDTH]
// CHECK: hierarchical_name = "top.used"{{.*}}vpi_scope_imports = [@{{[^],]*}}.ACTIVE_WIDTH, @{{[^],]*}}.EXPLICIT_ACTIVE, @{{[^],]*}}.HEADER_WIDTH]
// With USE = 0 the instance references only the header default.
// CHECK: hierarchical_name = "top.unused"{{.*}}vpi_scope_imports = [@{{[^],]*}}.HEADER_WIDTH]
