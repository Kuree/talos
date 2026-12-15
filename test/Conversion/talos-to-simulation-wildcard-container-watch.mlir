// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2.2: @* waits on what its statement reads. An element of
// a queue changes in place, so the wait also watches the queue. The statement
// reads it after the wait, so the watch is made again at the wait, on the
// queue current there; the one the statement made does not dominate the wait.
//
//   module top;
//     int q[$]; int y;
//     always @* y = q[1];
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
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
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 6 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 9 : i64}> {
            }
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                }
                talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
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


// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[Q:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: ^[[WAIT:bb[0-9]+]]:
// CHECK-NEXT: %[[LOADED:[0-9]+]] = simulation.ref.load %[[Q]]
// CHECK-NEXT: %[[WATCH:[0-9]+]] = simulation.managed.watch container_size %[[LOADED]]
// CHECK-NEXT: simulation.suspend.any %[[Q]], %[[WATCH]] edges [0, 0] to ^[[BODY:bb[0-9]+]]
// CHECK: ^[[BODY]]:
// CHECK-NEXT: simulation.ref.load %[[Q]]
// CHECK: simulation.container.read
// CHECK: cf.br ^[[WAIT]]
