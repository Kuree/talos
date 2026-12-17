// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.5.1, 7.4.5: writing a packed array element through an
// index out of its declared range or with x or z bits has no effect, so it
// cannot select an inactive member of the packed tagged union the element
// holds (11.9). The member check passes when the index names no element.
//
// typedef union tagged packed { logic [7:0] A; logic [7:0] B; } pk_t;
// module top;
//   pk_t [1:0] ppa;
//   struct packed { pk_t f; logic [3:0] g; } [1:0] pst;
//   logic [3:0] jx;
//   initial ppa[jx].B = 8'h5;
//   initial pst[jx].f.B = 8'h5;
// endmodule

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.pk_t <{hierarchical_name = "pk_t", name = "pk_t", node_id = 3 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64>}]} {
      }
      talos.sv.type.packed_union_type @s11 <{hierarchical_name = "$unit", node_id = 28 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> {
        talos.sv.symbol.field @s12.A <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".A", name = "A", node_id = 29 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.field @s13.B <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".B", name = "B", node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
      }
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.ppa <{hierarchical_name = "top.ppa", lifetime = 1 : i32, name = "ppa", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64: 0>}]} {
        }
        talos.sv.symbol.variable @s7.pst <{hierarchical_name = "top.pst", lifetime = 1 : i32, name = "pst", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.source_aggregate<"top", true, false, false, false, true, false, 13, 13, 13, 0, [{name = "f", ordinal = 0 : i32, packed_offset = 4 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}, {name = "g", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64: 0, 0>}]} {
        }
        talos.sv.symbol.variable @s8.jx <{hierarchical_name = "top.jx", lifetime = 1 : i32, name = "jx", node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 12 : i64, referenced_path = ".B", referenced_symbol = @s1.$root::@s2::@s11::@s13.B, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "B", packed_offset = 0 : i64} {
                talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64>}]} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.ppa", referenced_symbol = @s1.$root::@s4.top::@s5.top::@s6.ppa, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64: 0>}]} {
                  }
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s4.top::@s5.top::@s8.jx, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd5", is_implicit = true, is_signed = false} {
                talos.sv.expression.integer_literal <{constant_value = "8'd5", node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 21 : i64, referenced_path = ".B", referenced_symbol = @s1.$root::@s2::@s11::@s13.B, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "B", packed_offset = 0 : i64} {
                talos.sv.expression.member_access <{node_id = 22 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s4.top::@s5.top::@s14::@s15.f, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "f", packed_offset = 4 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64>}]} {
                  talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 13, 13, 13, 0, [{name = "f", ordinal = 0 : i32, packed_offset = 4 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}, {name = "g", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64: 0>}]} {
                    talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.pst", referenced_symbol = @s1.$root::@s4.top::@s5.top::@s7.pst, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.source_aggregate<"top", true, false, false, false, true, false, 13, 13, 13, 0, [{name = "f", ordinal = 0 : i32, packed_offset = 4 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}, {name = "g", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64: 0, 0>}]} {
                    }
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s4.top::@s5.top::@s8.jx, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd5", is_implicit = true, is_signed = false} {
                talos.sv.expression.integer_literal <{constant_value = "8'd5", node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.type.packed_struct_type @s14 <{hierarchical_name = "top", node_id = 31 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 13, 13, 13, 0, [{name = "f", ordinal = 0 : i32, packed_offset = 4 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}, {name = "g", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64: 0>}]} {
          talos.sv.symbol.field @s15.f <{bit_offset = 4 : i64, field_index = 0 : i64, hierarchical_name = "top.f", name = "f", node_id = 32 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "A", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "B", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.pk_t], path = array<i64>}]} {
          }
          talos.sv.symbol.field @s16.g <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.g", name = "g", node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.ref.array_element
// CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
// CHECK: %[[BELOW:.*]] = arith.cmpi sle, %{{.*}}, %c1_i65 : i65
// CHECK: %[[VALID:.*]] = arith.andi %[[KNOWN]], %[[BELOW]] : i1
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %[[VALID]], %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.ref.array_element
// CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq
// CHECK: %[[BELOW:.*]] = arith.cmpi sle, %{{.*}}, %c1_i65 : i65
// CHECK: %[[VALID:.*]] = arith.andi %[[KNOWN]], %[[BELOW]] : i1
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %[[VALID]], %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal
