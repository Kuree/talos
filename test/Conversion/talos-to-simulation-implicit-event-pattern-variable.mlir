// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A pattern gives its variables values, which nothing writes later. A block
// waits for the variable that is matched, whether the pattern is in the block
// or in a function that it calls (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 12.6).
//
// function automatic logic [7:0] f();
//   case (u) matches tagged A .v: return v; default: return 0; endcase
// endfunction
// always_comb y = f();
// always @* if (p matches '{4'h1, .w}) z = w; else z = 0;

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[U:[a-z0-9]+]]: !simulation.ref<!simulation.packed_union<
// CHECK: simulation.suspend.change %[[U]] to
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[P:[a-z0-9]+]]: !simulation.ref<!simulation.packed_struct<
// CHECK: simulation.suspend.change %[[P]] to
// CHECK-SAME: simulation.implicit_event_wait
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.U <{hierarchical_name = "U", name = "U", node_id = 3 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "None", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void}, {name = "A", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.U], path = array<i64>}]} {}
      talos.sv.type.type_alias @s4.P <{hierarchical_name = "P", name = "P", node_id = 4 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 12, 12, 12, 0, [{name = "o", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "x", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.P], path = array<i64>}]} {}
      talos.sv.type.packed_union_type @s20 <{hierarchical_name = "$unit", node_id = 55 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "None", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void}, {name = "A", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> {
        talos.sv.symbol.field @s21.None <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".None", name = "None", node_id = 56 : i64, semantic_type = !talos.void}> {}
        talos.sv.symbol.field @s22.A <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".A", name = "A", node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
      }
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s7.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 7 : i64, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "None", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void}, {name = "A", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.U], path = array<i64>}]} {}
        talos.sv.symbol.variable @s8.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 8 : i64, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 12, 12, 12, 0, [{name = "o", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "x", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.P], path = array<i64>}]} {}
        talos.sv.symbol.variable @s9.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
        talos.sv.symbol.variable @s10.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
        talos.sv.symbol.subroutine @s11.f <{hierarchical_name = "top.f", name = "f", node_id = 11 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s5.top::@s6.top::@s11.f::@s12.f, semantic_type = !talos.subroutine<() -> !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.pattern_case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = true, item_count = 1 : i64, item_filter_flags = array<i64: 0>, node_id = 12 : i64}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s7.u, semantic_type = !talos.source_aggregate<"$unit", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "None", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.void}, {name = "A", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.U], path = array<i64>}]} {}
            talos.sv.pattern.tagged <{field_ordinal = 1 : i64, node_id = 14 : i64, packed_offset = 0 : i64, referenced_path = ".A", referenced_symbol = @s1.$root::@s2::@s20::@s22.A}> {
              talos.sv.pattern.variable <{node_id = 15 : i64, referenced_path = "top.f.v", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s11.f::@s13::@s14.v}> {}
            }
            talos.sv.statement.block <{block_symbol = @s1.$root::@s5.top::@s6.top::@s11.f::@s13, node_id = 16 : i64}> {
              talos.sv.statement.return <{node_id = 17 : i64}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.f.v", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s11.f::@s13::@s14.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
              }
            }
            talos.sv.statement.return <{node_id = 19 : i64}> {
              talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd0", is_implicit = true, is_signed = false} {
                talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_implicit = true, is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
          talos.sv.symbol.variable @s12.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 23 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
          talos.sv.symbol.statement_block @s13 <{block_kind = 0 : i32, hierarchical_name = "top.f", node_id = 24 : i64}> {
            talos.sv.symbol.pattern_var @s14.v <{hierarchical_name = "top.f.v", is_const, name = "v", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 26 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s9.y, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 30 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s11.f, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, subroutine_kind = 0 : i32}> attributes {is_signed = false} {}
            }
          }
        }
        talos.sv.symbol.statement_block @s16 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 31 : i64}> {
          talos.sv.symbol.pattern_var @s17.w <{hierarchical_name = "top.w", is_const, name = "w", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
          talos.sv.symbol.statement_block @s18 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 33 : i64}> {}
        }
        talos.sv.symbol.procedural_block @s19 <{hierarchical_name = "top", node_id = 34 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 35 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 36 : i64}> {}
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 1>, has_else = true, node_id = 37 : i64}> {
              talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s8.p, semantic_type = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 12, 12, 12, 0, [{name = "o", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}, {name = "x", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.P], path = array<i64>}]} {}
              talos.sv.pattern.structure <{field_ordinals = array<i64: 0, 1>, node_id = 39 : i64}> {
                talos.sv.pattern.constant <{node_id = 40 : i64}> {
                  talos.sv.expression.conversion <{node_id = 41 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "4'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 42 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                  }
                }
                talos.sv.pattern.variable <{node_id = 43 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s16::@s17.w}> {}
              }
              talos.sv.statement.block <{block_symbol = @s1.$root::@s5.top::@s6.top::@s16::@s18, node_id = 44 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s10.z, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                    talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s16::@s17.w, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 50 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s10.z, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                  talos.sv.expression.conversion <{node_id = 52 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "8'd0", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "0", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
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
}
