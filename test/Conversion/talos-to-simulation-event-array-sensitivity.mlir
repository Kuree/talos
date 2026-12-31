// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3, 15.5.3: an index that is not constant ends
// the longest static prefix, so always_comb waits for the triggers of all
// events in the queue. How many there are is known at the wait, where the
// process reports each one.
//
//   module top;
//     event q[$]; int i; bit y;
//     always_comb y = q[i].triggered;
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!queue = !talos.queue<!talos.event, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {
        }
        talos.sv.symbol.variable @s6.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 6 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !bit}> attributes {is_signed = false} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !int}> attributes {is_signed = true} {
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

// CHECK: simulation.event.triggered
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.observer.reads_begin
// CHECK: %[[SIZE:[0-9]+]] = simulation.container.size %[[Q:[0-9]+]]
// CHECK: cf.br ^[[HEADER:bb[0-9]+]](
// CHECK: ^[[HEADER]](%[[INDEX:[0-9]+]]: i64):
// CHECK-NEXT: arith.cmpi ult, %[[INDEX]], %[[SIZE]]
// CHECK: %[[EVENT:[0-9]+]] = simulation.container.read %[[Q]], %[[INDEX]]
// CHECK-NEXT: %[[WATCH:[0-9]+]] = simulation.managed.watch event %[[EVENT]]
// CHECK-NEXT: simulation.observer.managed_read %{{.*}}, %[[WATCH]]
// CHECK: cf.br ^[[HEADER]](
// CHECK-NOT: simulation.managed.watch container_size
// CHECK: simulation.suspend.observe
