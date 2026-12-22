// RUN: talos-opt %s --lower-talos-to-sim | FileCheck %s

// A real member of an untagged union is watched by its value: X and Z bits that
// a 4-state member stores read as zeros in it, and 0.0 and -0.0 are one number
// although a union stores different bits for them (IEEE 1800-2023 9.4.2, 6.11.2,
// 7.3).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.suspend.change
// CHECK: simulation.suspend.observe {{.*}} : !simulation.observer<f64>, f64
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.suspend.change
// CHECK: simulation.suspend.observe {{.*}} : !simulation.observer<f64>, f64

!bits = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!logic = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!shared = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 64, 64, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !logic}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>
!known = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 64, 64, 0, [{name = "w", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !bits}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 5 : i64, semantic_type = !shared}> {
        }
        talos.sv.symbol.variable @s6.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, semantic_type = !known}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 9 : i64}> {
              talos.sv.expression.member_access <{node_id = 10 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9::@s11.r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "r", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.u, semantic_type = !shared}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.empty <{node_id = 12 : i64}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 14 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 15 : i64}> {
              talos.sv.expression.member_access <{node_id = 16 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12::@s14.r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "r", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.v, semantic_type = !known}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.empty <{node_id = 18 : i64}> {
            }
          }
        }
        talos.sv.type.unpacked_union_type @s9 <{hierarchical_name = "top", node_id = 19 : i64, semantic_type = !shared}> {
          talos.sv.symbol.field @s10.w <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.w", name = "w", node_id = 20 : i64, semantic_type = !logic}> {
          }
          talos.sv.symbol.field @s11.r <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.r", name = "r", node_id = 21 : i64, semantic_type = !talos.real}> {
          }
        }
        talos.sv.type.unpacked_union_type @s12 <{hierarchical_name = "top", node_id = 22 : i64, semantic_type = !known}> {
          talos.sv.symbol.field @s13.w <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.w", name = "w", node_id = 23 : i64, semantic_type = !bits}> {
          }
          talos.sv.symbol.field @s14.r <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.r", name = "r", node_id = 24 : i64, semantic_type = !talos.real}> {
          }
        }
      }
    }
  }
}

