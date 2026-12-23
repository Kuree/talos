// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// A ref port may name a member of a structure (IEEE 1800-2023 23.3.3.2). The
// port is the member's bits; the member has no object to be the vpiActual of
// the port's ref obj, so none is bound to it, but the port has the ref obj
// (37.14, 37.15).
// CHECK: simulation.vpi_definition_member.decl {{.*}} name "r" direction ref
// CHECK-NOT: simulation.vpi_definition_member.bind
// CHECK: simulation.port.decl 0 in 2 source 0 net = false at 32 : i1 inout ordinal 0 hierarchy "top.u.r"
// CHECK-NEXT: simulation.vpi_definition_member.relation {{.*}} selector 44 iterate ordinal 0 to <kind = port, id = 0 : i64>
// CHECK-NOT: simulation.vpi_definition_member.bind

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @sub <{definition_kind = 0 : i32, hierarchical_name = "sub", name = "sub", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @anon <{hierarchical_name = "$unit", node_id = 3 : i64}> {
    }
    talos.sv.symbol.instance @top_4 <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_5 <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.variable @s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 6 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "m", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> {
        }
        talos.sv.symbol.instance @u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 7 : i64, referenced_path = "sub", referenced_symbol = @sub}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 3 : i32, formal_name = "r", formal_ordinal = 0 : i64, formal_path = "top.u.r", formal_symbol = @root::@top_4::@top_5::@u::@sub_8::@r, formal_type = !talos.integral<1, false, false, 0 : 0, bit>, internal_path = "top.u.r", internal_symbol = @root::@top_4::@top_5::@u::@sub_8::@r_10, is_ansi = true, is_net = false, node_id = 8 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.member_access <{node_id = 9 : i64, referenced_path = "top.m", referenced_symbol = @root::@top_4::@top_5::@anon_11::@m, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "m", packed_offset = 32 : i64} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.s", referenced_symbol = @root::@top_4::@top_5::@s, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "m", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @sub_8 <{hierarchical_name = "top.u", name = "sub", node_id = 11 : i64}> {
            talos.sv.symbol.port @r <{direction = 3 : i32, hierarchical_name = "top.u.r", name = "r", node_id = 12 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
            talos.sv.symbol.variable @r_10 <{hierarchical_name = "top.u.r", lifetime = 1 : i32, name = "r", node_id = 13 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
        }
        talos.sv.type.unpacked_struct_type @anon_11 <{hierarchical_name = "top", node_id = 14 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "m", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> {
          talos.sv.symbol.field @a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.field @m <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.m", name = "m", node_id = 16 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
      }
    }
  }
}
