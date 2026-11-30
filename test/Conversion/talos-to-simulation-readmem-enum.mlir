// RUN: talos-opt %s --lower-talos-to-sim='vpi=read' | FileCheck %s

// Enum data is checked against the frontend-frozen numeric inventory before
// any memory write. An invalid word follows the LRM error-and-stop path.

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.transparent_member @s5.IDLE <{hierarchical_name = "top.IDLE", name = "IDLE", node_id = 5 : i64}> {
        }
        talos.sv.symbol.transparent_member @s6.RUN <{hierarchical_name = "top.RUN", name = "RUN", node_id = 6 : i64}> {
        }
        talos.sv.symbol.transparent_member @s7.DONE <{hierarchical_name = "top.DONE", name = "DONE", node_id = 7 : i64}> {
        }
        talos.sv.type.type_alias @s8.state_t <{hierarchical_name = "top.state_t", name = "state_t", node_id = 8 : i64, semantic_type = !talos.enum<"top.state_t", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.variable @s9.memory <{hierarchical_name = "top.memory", lifetime = 1 : i32, name = "memory", node_id = 9 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.enum<"top.state_t", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$readmemb", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, readmem_enum_element_values = ["3'b0", "3'b11", "3'b111"], semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "enum.mem", node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.enum<"top.state_t", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.memory", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.memory, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.enum<"top.state_t", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.empty_argument <{node_id = 16 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 3 x !talos.enum<"top.state_t", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-DAG: simulation.bytes.constant "ERROR: $readmemb: data value is outside the enumerated type"
// CHECK: %[[DATA:.*]], %[[KIND:.*]], %[[ADDRESS:.*]] = simulation.file.readmem_token {{.*}} <{radix = #simulation.radix<binary>}>
// CHECK: simulation.logic.constant 0 : i3, 0 : i3
// CHECK: simulation.logic.compare case_eq %[[DATA]],
// CHECK: simulation.logic.constant 3 : i3, 0 : i3
// CHECK: simulation.logic.compare case_eq %[[DATA]],
// CHECK: simulation.logic.constant -1 : i3, 0 : i3
// CHECK: simulation.logic.compare case_eq %[[DATA]],
// CHECK: cf.cond_br {{.*}}, ^[[WRITE:bb[0-9]+]], ^[[ENUM_ERROR:bb[0-9]+]]
// CHECK: ^[[WRITE]]:
// CHECK: simulation.ref.store %[[DATA]]
// CHECK: ^[[ENUM_ERROR]]:
// CHECK: simulation.display
