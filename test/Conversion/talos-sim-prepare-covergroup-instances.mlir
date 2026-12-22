// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// IEEE 1800-2023 19.3: a covergroup declared in a module is a type of each
// instance of that module. The semantic paths of the two groups name the
// definition `child`, so only the numbers in their symbols differ.
// CHECK: simulation.covergroup.decl @[[A:__talos_covergroup_cg_[0-9A-F]+]] schema
// CHECK-NOT: simulation.covergroup.decl @[[A]] schema
// CHECK: simulation.covergroup.decl @[[B:__talos_covergroup_cg_[0-9A-F]+]] schema
// CHECK-DAG: simulation.storage.decl {{.*}} !simulation.covergroup_handle<@[[A]]> design hierarchy "top.a.c"
// CHECK-DAG: simulation.storage.decl {{.*}} !simulation.covergroup_handle<@[[B]]> design hierarchy "top.b.c"

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @child <{definition_kind = 0 : i32, hierarchical_name = "child", name = "child", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 3 : i64}> {
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.instance @a <{hierarchical_name = "top.a", is_uninstantiated = false, name = "a", node_id = 6 : i64, referenced_path = "child", referenced_symbol = @child}> {
          talos.sv.symbol.instance_body @s7.child <{hierarchical_name = "top.a", name = "child", node_id = 7 : i64}> {
            talos.sv.type.covergroup_type @s8.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.a.cg", name = "cg", node_id = 8 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@body::@s7.child::@s8.cg>}> {
              talos.sv.symbol.covergroup_body @s9 <{hierarchical_name = "top.a.cg", node_id = 9 : i64, option_count = 0 : i64}> {
              }
            }
            talos.sv.symbol.variable @s23.c <{hierarchical_name = "top.a.c", lifetime = 1 : i32, name = "c", node_id = 33 : i64, semantic_type = !talos.covergroup_handle<@root::@body::@s7.child::@s8.cg>}> {
              talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 34 : i64, semantic_type = !talos.covergroup_handle<@root::@body::@s7.child::@s8.cg>}> attributes {is_signed = false} {
              }
            }
          }
        }
        talos.sv.symbol.instance @b <{hierarchical_name = "top.b", is_uninstantiated = false, name = "b", node_id = 35 : i64, referenced_path = "child", referenced_symbol = @child}> {
          talos.sv.symbol.instance_body @s25.child <{hierarchical_name = "top.b", name = "child", node_id = 36 : i64}> {
            talos.sv.type.covergroup_type @s26.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.b.cg", name = "cg", node_id = 37 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@body::@s25.child::@s26.cg>}> {
              talos.sv.symbol.covergroup_body @s27 <{hierarchical_name = "top.b.cg", node_id = 38 : i64, option_count = 0 : i64}> {
              }
            }
            talos.sv.symbol.variable @s41.c <{hierarchical_name = "top.b.c", lifetime = 1 : i32, name = "c", node_id = 62 : i64, semantic_type = !talos.covergroup_handle<@root::@body::@s25.child::@s26.cg>}> {
              talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 63 : i64, semantic_type = !talos.covergroup_handle<@root::@body::@s25.child::@s26.cg>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}
