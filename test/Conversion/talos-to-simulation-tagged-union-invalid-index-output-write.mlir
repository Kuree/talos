// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.4.5: a write through an invalid array index writes
// nothing, so it cannot select an inactive tagged union member (11.9). A
// target written by a subroutine's output argument or by a system function
// is a write target too: its member check passes when the index names no
// storage.
//
// typedef struct { int x; int y; } s_t;
// typedef union tagged { int i; s_t s; } pair_t;
// module top;
//   pair_t up[2];
//   logic [3:0] jx;
//   int r;
//   function automatic void fout(output int a); a = 7; endfunction
//   initial fout(up[jx].s.x);
//   initial r = $value$plusargs("n=%d", up[jx].s.y);
// endmodule

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.type_alias @s3.s_t <{hierarchical_name = "s_t", name = "s_t", node_id = 3 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
      }
      talos.sv.type.type_alias @s4.pair_t <{hierarchical_name = "pair_t", name = "pair_t", node_id = 4 : i64, semantic_type = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>}> attributes {vpi_vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
      }
      talos.sv.type.unpacked_union_type @s14 <{hierarchical_name = "$unit", node_id = 39 : i64, semantic_type = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
        talos.sv.symbol.field @s15.i <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".i", name = "i", node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.field @s16.s <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = ".s", name = "s", node_id = 41 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
        }
      }
      talos.sv.type.unpacked_struct_type @s17 <{hierarchical_name = "$unit", node_id = 42 : i64, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
        talos.sv.symbol.field @s18.x <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = ".x", name = "x", node_id = 43 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.field @s19.y <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = ".y", name = "y", node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
      }
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s7.up <{hierarchical_name = "top.up", lifetime = 1 : i32, name = "up", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
        }
        talos.sv.symbol.variable @s8.jx <{hierarchical_name = "top.jx", lifetime = 1 : i32, name = "jx", node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s9.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.subroutine @s10.fout <{hierarchical_name = "top.fout", name = "fout", node_id = 10 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.fout.a", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s10.fout::@s11.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s11.a <{direction = 1 : i32, hierarchical_name = "top.fout.a", name = "a", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fout", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 18 : i64, referenced_path = "top.fout", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s10.fout, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = ".x", referenced_symbol = @s1.$root::@s2::@s17::@s18.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 21 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s14::@s16.s, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                    talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.up", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s7.up, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                      }
                      talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s8.jx, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
                talos.sv.expression.empty_argument <{node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 26 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s9.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$value$plusargs", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s5.top::@s6.top}> attributes {is_signed = true} {
                talos.sv.expression.string_literal <{constant_value = "n=%d", node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 33 : i64, referenced_path = ".y", referenced_symbol = @s1.$root::@s2::@s17::@s19.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "y", packed_offset = 32 : i64} {
                    talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = ".s", referenced_symbol = @s1.$root::@s2::@s14::@s16.s, semantic_type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "s", packed_offset = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64>}]} {
                      talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 1>}]} {
                        talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.up", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s7.up, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"$unit", false, true, true, false, false, false, 0, 64, 64, 0, [{name = "i", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}]>}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s4.pair_t], path = array<i64: 0>}, {aliases = [@s1.$root::@s2::@s3.s_t], path = array<i64: 0, 1>}]} {
                        }
                        talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.jx", referenced_symbol = @s1.$root::@s5.top::@s6.top::@s8.jx, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                  talos.sv.expression.empty_argument <{node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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


// The output actual of fout.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal

// The destination of $value$plusargs.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[ACTIVE:.*]] = simulation.union.is_active
// CHECK: %[[NONE:.*]] = arith.xori %{{.*}}, %{{.*}} : i1
// CHECK: %[[PASS:.*]] = arith.ori %[[ACTIVE]], %[[NONE]] : i1
// CHECK: cf.cond_br %[[PASS]]
// CHECK: simulation.fatal
