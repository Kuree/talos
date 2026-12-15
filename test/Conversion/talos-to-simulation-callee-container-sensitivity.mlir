// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1 makes always_comb sensitive to what a called
// function reads. An element select of a queue is a static prefix (11.5.3),
// and the element changes in place, without a change of the queue handle:
// the block watches the queue itself, also one held in an unpacked array.
//
//   module top;
//     int q [$];
//     int qa [0:1][$];
//     int y, z;
//     function int g(); return q[2]; endfunction
//     function int h(); return qa[1][0]; endfunction
//     always_comb y = g();
//     always_comb z = h();
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!queues = !talos.ranged_unpacked_array<0 : 1 x !queue>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {
        }
        talos.sv.symbol.variable @s6.qa <{hierarchical_name = "top.qa", lifetime = 1 : i32, name = "qa", node_id = 6 : i64, semantic_type = !queues}> {
        }
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s8.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 8 : i64, semantic_type = !int}> {
        }
        // return q[2]
        talos.sv.symbol.subroutine @s9.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 9 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.g::@s10.g, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s10.g <{hierarchical_name = "top.g.g", is_compiler_generated, lifetime = 1 : i32, name = "g", node_id = 15 : i64, semantic_type = !int}> {
          }
        }
        // return qa[1][0]
        talos.sv.symbol.subroutine @s16.h <{default_lifetime = 1 : i32, hierarchical_name = "top.h", name = "h", node_id = 16 : i64, return_variable_path = "top.h.h", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s16.h::@s17.h, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 18 : i64}> {
            talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.element_select <{node_id = 20 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.qa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.qa, semantic_type = !queues}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s17.h <{hierarchical_name = "top.h.h", is_compiler_generated, lifetime = 1 : i32, name = "h", node_id = 24 : i64, semantic_type = !int}> {
          }
        }
        // always_comb y = g();
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 25 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
        // always_comb z = h();
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.z, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "h", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 34 : i64, referenced_path = "top.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[Q:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}
// CHECK: %[[LOADED:[0-9]+]] = simulation.ref.load %[[Q]]
// CHECK-NEXT: %[[WATCH:[0-9]+]] = simulation.managed.watch container_size %[[LOADED]]
// CHECK-NEXT: simulation.suspend.any %[[Q]], %[[WATCH]] edges [0, 0]

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[QA:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.queue<i32, 0>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}
// CHECK: %[[FIRST:[0-9]+]] = simulation.ref.subelement %[[QA]]{{\[\[}}0{{\]\]}}
// CHECK-NEXT: %[[FIRSTQ:[0-9]+]] = simulation.ref.load %[[FIRST]]
// CHECK-NEXT: %[[FIRSTW:[0-9]+]] = simulation.managed.watch container_size %[[FIRSTQ]]
// CHECK-NEXT: %[[SECOND:[0-9]+]] = simulation.ref.subelement %[[QA]]{{\[\[}}1{{\]\]}}
// CHECK-NEXT: %[[SECONDQ:[0-9]+]] = simulation.ref.load %[[SECOND]]
// CHECK-NEXT: %[[SECONDW:[0-9]+]] = simulation.managed.watch container_size %[[SECONDQ]]
// CHECK-NEXT: simulation.suspend.any %[[QA]], %[[FIRSTW]], %[[SECONDW]] edges [0, 0, 0]
