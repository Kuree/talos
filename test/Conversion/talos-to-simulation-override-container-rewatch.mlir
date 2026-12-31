// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 10.6, 9.4.2: a procedural continuous assignment whose value
// reads the elements of a queue changes when they change. The variable may
// hold another queue by the next evaluation, so the process that keeps the
// value up to date watches the elements of the queue the variable holds each
// time it evaluates the value, not the queue it held at the assignment.
//
//   module top;
//     int q[$]; int x;
//     initial assign x = q.sum();
//   endmodule

// CHECK-LABEL: simulation.func private @top.$override.{{[0-9]+}}(
// CHECK-SAME: schedule.prime_on_spawn
// CHECK-NOT: simulation.call
// CHECK: cf.br ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[UPDATE:bb[0-9]+]]:
// CHECK-NEXT: simulation.observer.reads_begin
// CHECK-NEXT: %[[VALUE:[0-9]+]] = simulation.call @[[EVAL:observer_[0-9_]+]](
// CHECK: simulation.dynamic_override %arg1 = %[[VALUE]]
// CHECK-NEXT: cf.br ^[[WAIT]]
// CHECK: ^[[WAIT]]:
// CHECK: %[[READS:[0-9]+]] = simulation.managed.watch.null
// CHECK-NEXT: simulation.suspend.any %arg2, %[[READS]] edges [0, 0] to ^[[UPDATE]]
// CHECK: simulation.func private @[[EVAL]](
// CHECK: %[[LOAD:[0-9]+]] = simulation.ref.load %arg1 :
// CHECK-NEXT: %[[WATCH:[0-9]+]] = simulation.managed.watch container_size %[[LOAD]]
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[WATCH]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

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
        talos.sv.symbol.variable @s6.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 6 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.procedural_assign <{is_force = false, node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

