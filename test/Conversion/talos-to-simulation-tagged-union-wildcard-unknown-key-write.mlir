// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.8.6: a write through an associative array key with x or z
// bits is ignored, so it cannot select an inactive tagged union member
// (11.9). A wildcard array boxes its key; the member check tests the key as
// written.
//
// typedef struct { int x; int y; } s_t;
// typedef union tagged { int i; s_t s; } pair_t;
// module top;
//   pair_t aw[*];
//   logic [7:0] kw;
//   initial aw[kw].s.x = 7;
// endmodule

!t4 = !talos.integral<32, true, false, 31 : 0, int>
!t3 = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!t2 = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t4}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t4}]>
!t1 = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t4}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !t2}]>
!t0 = !talos.assoc<!talos.untyped, !t1, true>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.s_t <{hierarchical_name = "s_t", name = "s_t", node_id = 3 : i64, semantic_type = !t2}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
      }
      talos.sv.type.type_alias @s4.pair_t <{hierarchical_name = "pair_t", name = "pair_t", node_id = 4 : i64, semantic_type = !t1}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
      }
      talos.sv.type.unpacked_union_type @s10 <{hierarchical_name = "$unit", node_id = 18 : i64, semantic_type = !t1}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
        talos.sv.symbol.field @s11.i <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".i", name = "i", node_id = 19 : i64, semantic_type = !t4}> {
        }
        talos.sv.symbol.field @s12.s <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".s", name = "s", node_id = 20 : i64, semantic_type = !t2}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
        }
      }
      talos.sv.type.unpacked_struct_type @s13 <{hierarchical_name = "$unit", node_id = 21 : i64, semantic_type = !t2}> {
        talos.sv.symbol.field @s14.x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".x", name = "x", node_id = 22 : i64, semantic_type = !t4}> {
        }
        talos.sv.symbol.field @s15.y <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = ".y", name = "y", node_id = 23 : i64, semantic_type = !t4}> {
        }
      }
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s7.aw <{hierarchical_name = "top.aw", lifetime = 1 : i32, name = "aw", node_id = 7 : i64, semantic_type = !t0}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 1>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1, 1>}]} {
        }
        talos.sv.symbol.variable @s8.kw <{hierarchical_name = "top.kw", lifetime = 1 : i32, name = "kw", node_id = 8 : i64, semantic_type = !t3}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !t4}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 12 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s13::@s14.x, semantic_type = !t4}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                talos.sv.expression.member_access <{node_id = 13 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s10::@s12.s, semantic_type = !t2}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                  talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !t1}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.aw", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s7.aw, semantic_type = !t0}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 1>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1, 1>}]} {
                    }
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.kw", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s8.kw, semantic_type = !t3}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !t4}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[WRITTEN:.*]] = simulation.ref.load %arg2
// CHECK: simulation.container.write %{{.*}}, %{{.*}}, %[[WRITTEN]]
// CHECK: %[[KEY:.*]] = simulation.box.pack
// CHECK: simulation.assoc.read %{{.*}}, %[[KEY]]
// CHECK: %[[FLAT:.*]] = simulation.packed.flatten %[[WRITTEN]]
// CHECK: %[[BITS:.*]] = simulation.logic.to_bits %[[FLAT]]
// CHECK: %[[KNOWN:.*]] = simulation.logic.from_bits %[[BITS]]
// CHECK: %[[VALID:.*]] = simulation.logic.compare case_eq %[[FLAT]], %[[KNOWN]]
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %[[VALID]], %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal
