// RUN: talos-opt %s --talos-sim-prepare \
// RUN:   | FileCheck %s

// Functional persistence needs the static schema even when early symbol DCE
// would otherwise remove an unused embedded covergroup. The supported option
// and class field make retention observable at pass level.
module attributes {coverage.metrics = ["functional"]} {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.type.class_type @class <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 4 : i64, semantic_type = !talos.class_handle<@root::@body::@class>, this_variable_path = "top.C::this", this_variable_symbol = @root::@instance::@body::@class::@this}> {
          talos.sv.type.covergroup_type @covergroup <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.C", node_id = 5 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@body::@class::@covergroup>}> {
            talos.sv.symbol.covergroup_body @covergroup_body <{hierarchical_name = "top.C", node_id = 6 : i64, option_count = 1 : i64}> {
              talos.sv.coverage.option <{node_id = 60 : i64, option_kind = 9 : i32, owner_kind = 0 : i32, owner_symbol = @covergroup, scope_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 61 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
          talos.sv.symbol.class_property @cg <{hierarchical_name = "top.C::cg", is_const, name = "cg", node_id = 7 : i64, semantic_type = !talos.covergroup_handle<@root::@body::@class::@covergroup>}> {
          }
          talos.sv.symbol.variable @this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 8 : i64, semantic_type = !talos.class_handle<@root::@body::@class>}> {
          }
        }
      }
    }
  }
}

// CHECK: simulation.covergroup.decl
// CHECK: simulation.class.field
// CHECK-SAME: debug_name = "cg"
