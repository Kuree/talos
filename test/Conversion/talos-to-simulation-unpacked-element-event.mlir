// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

// IEEE 1800-2017 9.4.2: an event expression may select a member of an
// aggregate as long as it reduces to a singular value, and only a change in
// that value is an event. The observer therefore captures the whole unpacked
// array along with the index and re-evaluates the selected element.

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.unpacked_element_event <{definition_kind = 0 : i32, hierarchical_name = "unpacked_element_event", name = "unpacked_element_event", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unpacked_element_event <{hierarchical_name = "unpacked_element_event", is_uninstantiated = false, name = "unpacked_element_event", node_id = 3 : i64, referenced_path = "unpacked_element_event", referenced_symbol = @s0.unpacked_element_event}> {
      talos.sv.symbol.instance_body @s4.unpacked_element_event <{hierarchical_name = "unpacked_element_event", name = "unpacked_element_event", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.mem <{hierarchical_name = "unpacked_element_event.mem", lifetime = 1 : i32, name = "mem", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<3 : 0 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>>}> {
        }
        talos.sv.symbol.variable @s6.idx <{hierarchical_name = "unpacked_element_event.idx", lifetime = 1 : i32, name = "idx", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {
        }
        talos.sv.symbol.variable @s7.out <{hierarchical_name = "unpacked_element_event.out", lifetime = 1 : i32, name = "out", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "unpacked_element_event", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 10 : i64}> {
              talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "unpacked_element_event.mem", referenced_symbol = @s1.$root::@s3.unpacked_element_event::@s4.unpacked_element_event::@s5.mem, semantic_type = !talos.ranged_unpacked_array<3 : 0 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "unpacked_element_event.idx", referenced_symbol = @s1.$root::@s3.unpacked_element_event::@s4.unpacked_element_event::@s6.idx, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "unpacked_element_event.out", referenced_symbol = @s1.$root::@s3.unpacked_element_event::@s4.unpacked_element_event::@s7.out, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "unpacked_element_event.mem", referenced_symbol = @s1.$root::@s3.unpacked_element_event::@s4.unpacked_element_event::@s5.mem, semantic_type = !talos.ranged_unpacked_array<3 : 0 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "unpacked_element_event.idx", referenced_symbol = @s1.$root::@s3.unpacked_element_event::@s4.unpacked_element_event::@s6.idx, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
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

// CHECK: simulation.func private @unit_0(
// CHECK-SAME: %[[MEM:[^:]*]]: !simulation.ref<!simulation.unpacked_array<3 : 0 x !simulation.packed_array<7 : 0 x !simulation.logic<1>>, #simulation.storage_layout<size = 4, alignment = 1, stride = 1, offsets = []>>>
// CHECK-SAME: %[[IDX:[^:]*]]: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK: %[[OBSERVER:.*]] = simulation.observer.bind @observer_
// CHECK-SAME: values(%[[MEM]], %[[IDX]], %[[MEM]], %[[IDX]]
// CHECK-SAME: captures 2 : !simulation.observer<!simulation.logic<8>>
// CHECK: simulation.suspend.observe %[[OBSERVER]],

// CHECK: simulation.func private @observer_
// CHECK: %[[ELEMENT:.*]] = simulation.ref.array_element
// CHECK: simulation.ref.load %[[ELEMENT]]
