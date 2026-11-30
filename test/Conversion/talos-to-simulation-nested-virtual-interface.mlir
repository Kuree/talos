// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @child_def <{definition_kind = 1 : i32, hierarchical_name = "child_if", name = "child_if", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @parent_def <{definition_kind = 1 : i32, hierarchical_name = "parent_if", name = "parent_if", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @top_body <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @parent <{hierarchical_name = "top.parent", is_uninstantiated = false, name = "parent", node_id = 6 : i64, referenced_path = "parent_if", referenced_symbol = @parent_def}> {
          talos.sv.symbol.instance_body @parent_body <{hierarchical_name = "top.parent", name = "parent_if", node_id = 7 : i64}> attributes {virtual_interface_identity = @root::@top_body::@parent} {
            talos.sv.symbol.instance @child <{hierarchical_name = "top.parent.child", is_uninstantiated = false, name = "child", node_id = 8 : i64, referenced_path = "child_if", referenced_symbol = @child_def}> {
              talos.sv.symbol.instance_body @child_body <{hierarchical_name = "top.parent.child", name = "child_if", node_id = 9 : i64}> attributes {virtual_interface_identity = @root::@top_body::@parent_body::@child} {
                talos.sv.symbol.subroutine @parent_bump <{hierarchical_name = "top.parent.child.bump", name = "bump", node_id = 23 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }
        talos.sv.symbol.instance @other <{hierarchical_name = "top.other", is_uninstantiated = false, name = "other", node_id = 19 : i64, referenced_path = "parent_if", referenced_symbol = @parent_def}> {
          talos.sv.symbol.instance_body @other_body <{hierarchical_name = "top.other", name = "parent_if", node_id = 20 : i64}> attributes {virtual_interface_identity = @root::@top_body::@parent} {
            talos.sv.symbol.instance @other_child <{hierarchical_name = "top.other.child", is_uninstantiated = false, name = "child", node_id = 21 : i64, referenced_path = "child_if", referenced_symbol = @child_def}> {
              talos.sv.symbol.instance_body @other_child_body <{hierarchical_name = "top.other.child", name = "child_if", node_id = 22 : i64}> attributes {virtual_interface_identity = @root::@top_body::@parent_body::@child} {
                talos.sv.symbol.subroutine @other_bump <{hierarchical_name = "top.other.child.bump", name = "bump", node_id = 24 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }
        talos.sv.symbol.variable @parent_handle <{hierarchical_name = "top.parent_handle", lifetime = 1 : i32, name = "parent_handle", node_id = 10 : i64, semantic_type = !talos.virtual_interface<@root::@top_body::@parent, "">}> {}
        talos.sv.symbol.variable @child_handle <{hierarchical_name = "top.child_handle", lifetime = 1 : i32, name = "child_handle", node_id = 11 : i64, semantic_type = !talos.virtual_interface<@root::@top_body::@parent_body::@child, "">}> {}
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 13 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.virtual_interface<@root::@top_body::@parent_body::@child, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.child_handle", referenced_symbol = @root::@top::@top_body::@child_handle, semantic_type = !talos.virtual_interface<@root::@top_body::@parent_body::@child, "">}> attributes {is_signed = false} {}
                talos.sv.expression.member_access <{node_id = 17 : i64, referenced_path = "top.parent_if.child", referenced_symbol = @root::@top::@top_body::@parent::@parent_body::@child, semantic_type = !talos.virtual_interface<@root::@top_body::@parent_body::@child, "">}> attributes {is_signed = false, member_name = "child"} {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.parent_handle", referenced_symbol = @root::@top::@top_body::@parent_handle, semantic_type = !talos.virtual_interface<@root::@top_body::@parent, "">}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "bump", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 31 : i64, referenced_path = "top.parent_if.child.bump", referenced_symbol = @root::@top::@top_body::@type_parent::@type_parent_body::@type_child::@type_child_body::@type_bump, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.parent_handle", referenced_symbol = @root::@top::@top_body::@parent_handle, semantic_type = !talos.virtual_interface<@root::@top_body::@parent, "">}> attributes {is_signed = false} {}
              }
            }
          }
        }
        talos.sv.symbol.instance @type_parent <{hierarchical_name = "top.parent_if", is_uninstantiated = false, is_virtual_interface_type_instance = true, name = "parent_if", node_id = 25 : i64, referenced_path = "parent_if", referenced_symbol = @parent_def}> {
          talos.sv.symbol.instance_body @type_parent_body <{hierarchical_name = "top.parent_if", name = "parent_if", node_id = 26 : i64}> attributes {is_virtual_interface_type_instance = true, virtual_interface_identity = @root::@top_body::@parent} {
            talos.sv.symbol.instance @type_child <{hierarchical_name = "top.parent_if.child", is_uninstantiated = false, name = "child", node_id = 27 : i64, referenced_path = "child_if", referenced_symbol = @child_def}> {
              talos.sv.symbol.instance_body @type_child_body <{hierarchical_name = "top.parent_if.child", name = "child_if", node_id = 28 : i64}> attributes {virtual_interface_identity = @root::@top_body::@parent_body::@child} {
                talos.sv.symbol.subroutine @type_bump <{hierarchical_name = "top.parent_if.child.bump", name = "bump", node_id = 29 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-DAG: simulation.scope.decl [[PARENT:[0-9]+]] parent {{[0-9]+}} hierarchy "top.parent" {{.*}} interface "@root::@top_body::@parent"
// CHECK-DAG: simulation.scope.decl [[CHILD:[0-9]+]] parent [[PARENT]] hierarchy "top.parent.child" {{.*}} interface "@root::@top_body::@parent_body::@child"
// CHECK-DAG: simulation.scope.decl [[OTHER:[0-9]+]] parent {{[0-9]+}} hierarchy "top.other" {{.*}} interface "@root::@top_body::@parent"
// CHECK-DAG: simulation.scope.decl [[OTHER_CHILD:[0-9]+]] parent [[OTHER]] hierarchy "top.other.child" {{.*}} interface "@root::@top_body::@parent_body::@child"
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: [[EXPECTED:%.*]] = arith.constant [[PARENT]] : i64
// CHECK: [[SCOPE:%.*]] = simulation.virtual_interface.scope {{%.*}} : !simulation.virtual_interface<"@root::@top_body::@parent", "">
// CHECK: arith.cmpi eq, [[SCOPE]], [[EXPECTED]] : i64
// CHECK: [[BOUND:%.*]] = simulation.virtual_interface.bind [[CHILD]] : !simulation.virtual_interface<"@root::@top_body::@parent_body::@child", "">
// CHECK: cf.br {{.*}}([[BOUND]] : !simulation.virtual_interface<"@root::@top_body::@parent_body::@child", "">)
// CHECK: [[OTHER_EXPECTED:%.*]] = arith.constant {{.*}} [[OTHER]] : i64
// CHECK: arith.cmpi eq, [[SCOPE]], [[OTHER_EXPECTED]] : i64
// CHECK: [[OTHER_BOUND:%.*]] = simulation.virtual_interface.bind [[OTHER_CHILD]] : !simulation.virtual_interface<"@root::@top_body::@parent_body::@child", "">
// CHECK: cf.br {{.*}}([[OTHER_BOUND]] : !simulation.virtual_interface<"@root::@top_body::@parent_body::@child", "">)
// CHECK: simulation.fatal
// CHECK: simulation.call @unit_
// CHECK: simulation.call @unit_
