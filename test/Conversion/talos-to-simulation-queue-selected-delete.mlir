// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.10 makes `$` the current last queue index. A mutating
// method on an element selected by `$-1` must resolve that bound before it
// captures the selected dynamic-array lvalue.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[PARENT:.*]] = simulation.ref.load
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[PARENT]]
// CHECK: %[[LAST:.*]] = arith.subi %[[SIZE]],
// CHECK: %[[INDEX:.*]] = arith.subi {{.*}},
// CHECK: %[[CHILD:.*]] = simulation.container.read %[[PARENT]], {{.*}}
// CHECK: %[[IS_NULL:.*]] = simulation.managed.is_null %[[CHILD]]
// CHECK-NOT: simulation.container.clone
// CHECK: ^bb{{[0-9]+}}(%[[MUTABLE:[^:]+]]: !simulation.dynamic_array<!simulation.logic<32>>):
// CHECK-NEXT: simulation.container.delete %[[MUTABLE]]
// CHECK-NEXT: cf.cond_br %[[IS_NULL]], ^[[PUBLISH:bb[0-9]+]], ^bb
// CHECK: ^[[PUBLISH]]:
// CHECK: simulation.container.write {{.*}}, {{.*}}, %[[MUTABLE]] <{owned}>

module {
  talos.sv.symbol.definition @s0.queue_selected_delete <{
    definition_kind = 0 : i32, hierarchical_name = "queue_selected_delete",
    name = "queue_selected_delete", node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.queue_selected_delete <{
      hierarchical_name = "queue_selected_delete", is_uninstantiated = false,
      name = "queue_selected_delete", node_id = 3 : i64,
      referenced_path = "queue_selected_delete",
      referenced_symbol = @s0.queue_selected_delete
    }> {
      talos.sv.symbol.instance_body @s4.queue_selected_delete <{
        hierarchical_name = "queue_selected_delete",
        name = "queue_selected_delete", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.queue <{
          hierarchical_name = "queue_selected_delete.queue", lifetime = 1 : i32,
          name = "queue", node_id = 5 : i64,
          semantic_type = !talos.queue<!talos.dynarray<!talos.integral<32, true, true, 31 : 0, integer>>, 0>
        }> {
        }
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "queue_selected_delete", node_id = 6 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "delete",
              constraint_restrictions = [], defaulted_arguments = array<i64: 0>,
              has_inline_constraints = false, has_iterator_expression = false,
              has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true,
              node_id = 8 : i64, semantic_type = !talos.void,
              subroutine_kind = 0 : i32
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.element_select <{
                node_id = 9 : i64,
                semantic_type = !talos.dynarray<!talos.integral<32, true, true, 31 : 0, integer>>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.named_value <{
                  node_id = 10 : i64,
                  referenced_path = "queue_selected_delete.queue",
                  referenced_symbol = @s1.$root::@s3.queue_selected_delete::@s4.queue_selected_delete::@s5.queue,
                  semantic_type = !talos.queue<!talos.dynarray<!talos.integral<32, true, true, 31 : 0, integer>>, 0>
                }> attributes {
                  is_signed = false
                } {
                }
                talos.sv.expression.binary_op <{
                  node_id = 11 : i64, operator_kind = 1 : i32,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {
                  talos.sv.expression.conversion <{
                    node_id = 12 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_implicit = true, is_signed = true
                  } {
                    talos.sv.expression.unbounded_literal <{
                      node_id = 13 : i64,
                      semantic_type = !talos.unbounded
                    }> attributes {
                      is_signed = false
                    } {
                    }
                  }
                  talos.sv.expression.integer_literal <{
                    constant_value = "1", is_declared_unsized = true, node_id = 14 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
