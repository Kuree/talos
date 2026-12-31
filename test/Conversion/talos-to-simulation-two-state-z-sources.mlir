// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' --verify-diagnostics | FileCheck %s
// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0 vpi=full' -o /dev/null 2>&1 | FileCheck %s --check-prefix=VPIFULL

// Design-level z-source rule (HighZMasks, IEEE 1800-2023 6.3.1, 28.7, 28.12,
// 28.16): opaque 4-state drivers onto pulled nets warn only if the design has
// a z source; 2-state drivers never warn; wide ?: 'z drivers get 2 banks.

// 1. No z source: casez/?, pattern_case/?, ==?/?, inside/?, string "z?=%d",
// constant-on bufif1/tranif1, clean resolution function, 2-state DPI import,
// 2-state $value$plusargs/$readmemh/$sscanf/$fread, undriven 2-state wire,
// fully driven 4-state unpacked array -> zero warnings; warns under vpi=full.
// CHECK-LABEL: simulation.design
// VPIFULL: z-sources.mlir:[[#@LINE+19]]:{{[0-9]+}}: warning: with --two-state, a z from 't.v' drives this pulled net to 0
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!b4 = !talos.ranged_packed_array<3 : 0 x !b1>
!u4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
!u2 = !talos.ranged_unpacked_array<0 : 1 x !b4>
!s5 = !talos.ranged_packed_array<39 : 0 x !b1>
!s2 = !talos.ranged_packed_array<15 : 0 x !b1>
!s1 = !talos.ranged_packed_array<7 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @bv <{hierarchical_name = "t.b", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !b4}> {}
        talos.sv.symbol.variable @m2 <{hierarchical_name = "t.m2", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !u2}> {}
        talos.sv.symbol.variable @fd <{hierarchical_name = "t.fd", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {} }
        talos.sv.symbol.net @w2 <{hierarchical_name = "t.w2", is_implicit = false, net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !b4}> {}
        talos.sv.symbol.net @wg <{hierarchical_name = "t.wg", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @ws <{hierarchical_name = "t.ws", is_implicit = false, net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @ua <{hierarchical_name = "t.ua", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !u4}> {}
        talos.sv.symbol.subroutine @resclean <{hierarchical_name = "t.resclean", name = "resclean", node_id = 13 : i64, return_variable_path = "t.resclean.rv", return_variable_symbol = @r::@t::@b::@resclean::@rv, semantic_type = !talos.subroutine<(!talos.dynarray<!l1>) -> !l1, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 14 : i64}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 15 : i64, semantic_type = !l1}> {} }
          talos.sv.symbol.formal_argument @a <{direction = 0 : i32, hierarchical_name = "t.resclean.a", node_id = 16 : i64, semantic_type = !talos.dynarray<!l1>}> {}
          talos.sv.symbol.variable @rv <{hierarchical_name = "t.resclean.rv", is_compiler_generated, node_id = 17 : i64, semantic_type = !l1}> {}
        }
        talos.sv.type.net_type @ntclean <{data_type = !l1, hierarchical_name = "t.ntclean", is_builtin = false, name = "ntclean", net_kind = 14 : i32, node_id = 18 : i64, resolution_function_path = "t.resclean", resolution_function_symbol = @r::@t::@b::@resclean, semantic_type = !l1}> {}
        talos.sv.symbol.net @nc <{hierarchical_name = "t.nc", is_implicit = false, net_kind = 14 : i32, nettype_path = "t.ntclean", nettype_symbol = @r::@t::@b::@ntclean, node_id = 19 : i64, resolution_function_path = "t.resclean", resolution_function_symbol = @r::@t::@b::@resclean, semantic_type = !l1}> {}
        talos.sv.symbol.subroutine @dpi2 <{dpi_c_identifier = "dpi2", hierarchical_name = "t.dpi2", is_dpi_import, name = "dpi2", node_id = 20 : i64, semantic_type = !talos.subroutine<(!l4) -> !i32, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @a0 <{direction = 0 : i32, node_id = 21 : i64, semantic_type = !l4}> {}
        }
        talos.sv.symbol.primitive_instance @g1 <{hierarchical_name = "t.g1", node_id = 22 : i64}> attributes {primitive_name = "bufif1"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "t.wg", referenced_symbol = @wg, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 25 : i64, semantic_type = !l1}> {} }
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 26 : i64, semantic_type = !l1}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 27 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.primitive_instance @sw1 <{hierarchical_name = "t.sw1", node_id = 28 : i64}> attributes {primitive_name = "tranif1"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "t.wg", referenced_symbol = @wg, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 31 : i64, semantic_type = !l1}> {} }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "t.ws", referenced_symbol = @ws, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 34 : i64, semantic_type = !l1}> {} }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 35 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.continuous_assign @ua0 <{hierarchical_name = "t", node_id = 36 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !l4}> { talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "t.ua", referenced_symbol = @ua, semantic_type = !u4}> {} talos.sv.expression.integer_literal <{constant_value = "0", node_id = 40 : i64, semantic_type = !i32}> {} } talos.sv.expression.integer_literal <{constant_value = "4'b0101", node_id = 41 : i64, semantic_type = !l4}> {} }
        }
        talos.sv.symbol.continuous_assign @ua1 <{hierarchical_name = "t", node_id = 42 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !l4}> { talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "t.ua", referenced_symbol = @ua, semantic_type = !u4}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 46 : i64, semantic_type = !i32}> {} } talos.sv.expression.integer_literal <{constant_value = "4'b1010", node_id = 47 : i64, semantic_type = !l4}> {} }
        }
        talos.sv.symbol.statement_block @pblk <{block_kind = 0 : i32, hierarchical_name = "t", node_id = 48 : i64}> {}
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 49 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 50 : i64}> {
            talos.sv.statement.case <{check_kind = 0 : i32, condition_kind = 2 : i32, has_default = true, item_count = 1 : i64, item_label_counts = array<i64: 1>, node_id = 51 : i64}> {
              talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 53 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1???"} {}
              talos.sv.statement.empty <{node_id = 54 : i64}> {}
              talos.sv.statement.empty <{node_id = 55 : i64}> {}
            }
            talos.sv.statement.pattern_case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = false, item_count = 1 : i64, item_filter_flags = array<i64: 0>, node_id = 56 : i64}> {
              talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {}
              talos.sv.pattern.constant <{node_id = 58 : i64}> { talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 59 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1zzz"} {} }
              talos.sv.statement.block <{block_symbol = @pblk, node_id = 60 : i64}> { talos.sv.statement.empty <{node_id = 61 : i64}> {} }
            }
            talos.sv.statement.expression_statement <{node_id = 62 : i64}> { talos.sv.expression.binary_op <{node_id = 63 : i64, operator_kind = 17 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 65 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1?z0"} {} } }
            talos.sv.statement.expression_statement <{node_id = 66 : i64}> { talos.sv.expression.inside <{item_count = 1 : i64, node_id = 67 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {} talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 69 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1?0?"} {} } }
            talos.sv.statement.expression_statement <{node_id = 70 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$value$plusargs", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 71 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.string_literal <{constant_value = "z?=%d", node_id = 72 : i64, semantic_type = !s5}> {} talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "t.b", referenced_symbol = @bv, semantic_type = !b4}> {} } }
            talos.sv.statement.expression_statement <{node_id = 74 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$readmemh", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 75 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> { talos.sv.expression.string_literal <{constant_value = "f", node_id = 76 : i64, semantic_type = !s1}> {} talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "t.m2", referenced_symbol = @m2, semantic_type = !u2}> {} } }
            talos.sv.statement.expression_statement <{node_id = 78 : i64}> { talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$sscanf", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 79 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.string_literal <{constant_value = "1", node_id = 80 : i64, semantic_type = !s1}> {} talos.sv.expression.string_literal <{constant_value = "%d", node_id = 81 : i64, semantic_type = !s2}> {} talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "t.b", referenced_symbol = @bv, semantic_type = !b4}> {} } }
            talos.sv.statement.expression_statement <{node_id = 83 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$fread", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 84 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "t.b", referenced_symbol = @bv, semantic_type = !b4}> {} talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "t.fd", referenced_symbol = @fd, semantic_type = !i32}> {} } }
          }
        }
      }
    }
  }
}

// -----

// 2. Form 1: ? literal outside case items/patterns -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.variable @q <{hierarchical_name = "t.q", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 5 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'b?"} {} }
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 6 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
      }
    }
  }
}

// -----

// 3. Form 2a: gate that can release (bufif1 with variable control) -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @en <{hierarchical_name = "t.en", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @w <{hierarchical_name = "t.w", is_implicit = false, net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !l1}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 6 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
        talos.sv.symbol.primitive_instance @g <{hierarchical_name = "t.g", node_id = 8 : i64}> attributes {primitive_name = "bufif1"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.w", referenced_symbol = @w, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 11 : i64, semantic_type = !l1}> {} }
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 12 : i64, semantic_type = !l1}> {}
          talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "t.en", referenced_symbol = @en, semantic_type = !b1}> {}
        }
      }
    }
  }
}

// -----

// 4. Form 2b: switch that can release (tranif1 with variable control) -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @en <{hierarchical_name = "t.en", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a <{hierarchical_name = "t.a", is_implicit = false, net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 6 : i64, semantic_type = !l1}> {} }
        talos.sv.symbol.net @bn <{hierarchical_name = "t.b", is_implicit = false, net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 8 : i64, semantic_type = !l1}> {} }
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 9 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
        talos.sv.symbol.primitive_instance @sw <{hierarchical_name = "t.sw", node_id = 11 : i64}> attributes {primitive_name = "tranif1"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "t.a", referenced_symbol = @a, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 14 : i64, semantic_type = !l1}> {} }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "t.b", referenced_symbol = @bn, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 17 : i64, semantic_type = !l1}> {} }
          talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "t.en", referenced_symbol = @en, semantic_type = !b1}> {}
        }
      }
    }
  }
}

// -----

// 5. Form 2c: highz0 drive strength -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @w <{drive_strength0 = 4 : i32, drive_strength1 = 1 : i32, hierarchical_name = "t.w", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 5 : i64, semantic_type = !l1}> {} }
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 6 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
      }
    }
  }
}

// -----

// 6. Form 3: partly driven 4-state unpacked array net -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!u4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @ua <{hierarchical_name = "t.ua", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !u4}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 5 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {} }
        talos.sv.symbol.continuous_assign @ua0 <{hierarchical_name = "t", node_id = 7 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !l4}> { talos.sv.expression.element_select <{node_id = 9 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.ua", referenced_symbol = @ua, semantic_type = !u4}> {} talos.sv.expression.integer_literal <{constant_value = "0", node_id = 11 : i64, semantic_type = !i32}> {} } talos.sv.expression.integer_literal <{constant_value = "4'b0101", node_id = 12 : i64, semantic_type = !l4}> {} }
        }
      }
    }
  }
}

// -----

// 7. Form 4: resolution function with z -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.subroutine @resz <{hierarchical_name = "t.resz", name = "resz", node_id = 3 : i64, return_variable_path = "t.resz.rv", return_variable_symbol = @r::@t::@b::@resz::@rv, semantic_type = !talos.subroutine<(!talos.dynarray<!l1>) -> !l1, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 4 : i64}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 5 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {} }
          talos.sv.symbol.formal_argument @a <{direction = 0 : i32, hierarchical_name = "t.resz.a", node_id = 6 : i64, semantic_type = !talos.dynarray<!l1>}> {}
          talos.sv.symbol.variable @rv <{hierarchical_name = "t.resz.rv", is_compiler_generated, node_id = 7 : i64, semantic_type = !l1}> {}
        }
        talos.sv.type.net_type @ntz <{data_type = !l1, hierarchical_name = "t.ntz", is_builtin = false, name = "ntz", net_kind = 14 : i32, node_id = 8 : i64, resolution_function_path = "t.resz", resolution_function_symbol = @r::@t::@b::@resz, semantic_type = !l1}> {}
        talos.sv.symbol.variable @en <{hierarchical_name = "t.en", lifetime = 1 : i32, node_id = 9 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s <{hierarchical_name = "t.s", is_implicit = false, net_kind = 14 : i32, nettype_path = "t.ntz", nettype_symbol = @r::@t::@b::@ntz, node_id = 10 : i64, resolution_function_path = "t.resz", resolution_function_symbol = @r::@t::@b::@resz, semantic_type = !l1}> { talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.en", referenced_symbol = @en, semantic_type = !b1}> {} } }
        // expected-warning @below {{with --two-state, a z from 't.s' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 13 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "t.s", referenced_symbol = @s, semantic_type = !l1}> {} }
      }
    }
  }
}

// -----

// 8. Form 5a: DPI import returning 4-state logic -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.subroutine @dpi4 <{dpi_c_identifier = "dpi4", hierarchical_name = "t.dpi4", is_dpi_import, name = "dpi4", node_id = 3 : i64, semantic_type = !talos.subroutine<() -> !l1, false>, subroutine_kind = 0 : i32}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 5 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
      }
    }
  }
}

// -----

// 9. Form 5b: DPI import with output 4-state argument -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.subroutine @dpi_out <{dpi_c_identifier = "dpi_out", hierarchical_name = "t.dpi_out", is_dpi_import, name = "dpi_out", node_id = 3 : i64, semantic_type = !talos.subroutine<(!l1) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @x <{direction = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !l1}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 6 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
      }
    }
  }
}

// -----

// 10. Form 5c: DPI export with input 4-state argument -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.subroutine @dpi_exp <{default_lifetime = 1 : i32, dpi_export_c_identifier = "dpi_exp", hierarchical_name = "t.dpi_exp", name = "dpi_exp", node_id = 3 : i64, semantic_type = !talos.subroutine<(!l1) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 4 : i64}> {}
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "t.dpi_exp.x", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
      }
    }
  }
}

// -----

// 11. Form 6a: $readmemh into 4-state array -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!u4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
!s1 = !talos.ranged_packed_array<7 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @m <{hierarchical_name = "t.m", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !u4}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 5 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l4}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 7 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$readmemh", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> { talos.sv.expression.string_literal <{constant_value = "f", node_id = 10 : i64, semantic_type = !s1}> {} talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.m", referenced_symbol = @m, semantic_type = !u4}> {} } }
        }
      }
    }
  }
}

// -----

// 12. Form 6b: $value$plusargs into 4-state logic -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!s4 = !talos.ranged_packed_array<31 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 4 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 6 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$value$plusargs", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 8 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.string_literal <{constant_value = "v=%b", node_id = 9 : i64, semantic_type = !s4}> {} talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} } }
        }
      }
    }
  }
}

// -----

// 13. Form 6c: $sscanf into 4-state logic -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!s2 = !talos.ranged_packed_array<15 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 4 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 6 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> { talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$sscanf", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 8 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.string_literal <{constant_value = "1z", node_id = 9 : i64, semantic_type = !s2}> {} talos.sv.expression.string_literal <{constant_value = "%b", node_id = 10 : i64, semantic_type = !s2}> {} talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} } }
        }
      }
    }
  }
}

// -----

// 14. Form 6d: $fscanf into 4-state logic -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!s2 = !talos.ranged_packed_array<15 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.variable @fd <{hierarchical_name = "t.fd", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !i32}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 5 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 7 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> { talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$fscanf", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 9 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.fd", referenced_symbol = @fd, semantic_type = !i32}> {} talos.sv.expression.string_literal <{constant_value = "%b", node_id = 11 : i64, semantic_type = !s2}> {} talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} } }
        }
      }
    }
  }
}

// -----

// 15. Form 6e: $fread into 4-state logic -> warns.
// CHECK-LABEL: simulation.design
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.variable @fd <{hierarchical_name = "t.fd", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !i32}> {}
        // expected-warning @below {{with --two-state, a z from 't.v' drives this pulled net to 0}}
        talos.sv.symbol.net @t1 <{hierarchical_name = "t.t1", is_implicit = false, net_kind = 8 : i32, node_id = 5 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 7 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$fread", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 9 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.v", referenced_symbol = @v, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.fd", referenced_symbol = @fd, semantic_type = !i32}> {} } }
        }
      }
    }
  }
}

// -----

// 16. Type coverage in a design with a z source: 2-state drivers emit zero
// warnings; 4-state opaque drivers (>64b, >128b, packed/unpacked struct/union,
// unpacked array) each warn once; wide ?: 'z gets 2 strength banks.
// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl {{.*}} hierarchy "t.e80" {{.*}}simulation.strength_bank = 0
// CHECK: simulation.driver.decl {{.*}} hierarchy "t.e80" {{.*}}simulation.strength_bank = 1
// CHECK: simulation.driver.decl {{.*}} hierarchy "t.e144" {{.*}}simulation.strength_bank = 0
// CHECK: simulation.driver.decl {{.*}} hierarchy "t.e144" {{.*}}simulation.strength_bank = 1
!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!b4 = !talos.ranged_packed_array<3 : 0 x !b1>
!l80 = !talos.ranged_packed_array<79 : 0 x !l1>
!b80 = !talos.ranged_packed_array<79 : 0 x !b1>
!l144 = !talos.ranged_packed_array<143 : 0 x !l1>
!b144 = !talos.ranged_packed_array<143 : 0 x !b1>
!ps2 = !talos.source_aggregate<"ps2_t", true, false, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 4 : i64, type = !b4}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b4}]>
!ps4 = !talos.source_aggregate<"ps4_t", true, false, false, false, false, false, 8, 8, 8, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 4 : i64, type = !l4}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b4}]>
!pu2 = !talos.source_aggregate<"pu2_t", true, true, false, false, false, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !b4}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b4}]>
!pu4 = !talos.source_aggregate<"pu4_t", true, true, false, false, false, false, 4, 4, 4, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l4}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b4}]>
!ua2 = !talos.ranged_unpacked_array<0 : 1 x !b4>
!ua4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
!us2 = !talos.source_aggregate<"us2_t", false, false, false, false, false, false, 0, 4, 4, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !b4}]>
!us4 = !talos.source_aggregate<"us4_t", false, false, false, false, false, false, 0, 4, 4, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l4}]>
!uu2 = !talos.source_aggregate<"uu2_t", false, true, false, false, false, false, 0, 4, 4, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !b4}]>
!uu4 = !talos.source_aggregate<"uu4_t", false, true, false, false, false, false, 0, 4, 4, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l4}]>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 2 : i64}> {
        talos.sv.type.unpacked_struct_type @tus2 <{node_id = 200 : i64, semantic_type = !us2}> { talos.sv.symbol.field @fx0 <{bit_offset = 0 : i64, field_index = 0 : i64, name = "x", node_id = 201 : i64, semantic_type = !b4}> {} }
        talos.sv.type.unpacked_struct_type @tus4 <{node_id = 202 : i64, semantic_type = !us4}> { talos.sv.symbol.field @fx1 <{bit_offset = 0 : i64, field_index = 0 : i64, name = "x", node_id = 203 : i64, semantic_type = !l4}> {} }
        talos.sv.type.unpacked_union_type @tuu2 <{node_id = 204 : i64, semantic_type = !uu2}> { talos.sv.symbol.field @fx2 <{bit_offset = 0 : i64, field_index = 0 : i64, name = "x", node_id = 205 : i64, semantic_type = !b4}> {} }
        talos.sv.type.unpacked_union_type @tuu4 <{node_id = 206 : i64, semantic_type = !uu4}> { talos.sv.symbol.field @fx3 <{bit_offset = 0 : i64, field_index = 0 : i64, name = "x", node_id = 207 : i64, semantic_type = !l4}> {} }
        talos.sv.symbol.variable @e <{hierarchical_name = "t.e", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @zsrc <{hierarchical_name = "t.zsrc", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> { talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {} }
        talos.sv.symbol.variable @b80 <{hierarchical_name = "t.b80", lifetime = 1 : i32, node_id = 10 : i64, semantic_type = !b80}> {}
        talos.sv.symbol.variable @b144 <{hierarchical_name = "t.b144", lifetime = 1 : i32, node_id = 11 : i64, semantic_type = !b144}> {}
        talos.sv.symbol.variable @ps2 <{hierarchical_name = "t.ps2", lifetime = 1 : i32, node_id = 12 : i64, semantic_type = !ps2}> {}
        talos.sv.symbol.variable @pu2 <{hierarchical_name = "t.pu2", lifetime = 1 : i32, node_id = 13 : i64, semantic_type = !pu2}> {}
        talos.sv.symbol.variable @ua2 <{hierarchical_name = "t.ua2", lifetime = 1 : i32, node_id = 14 : i64, semantic_type = !ua2}> {}
        talos.sv.symbol.variable @us2 <{hierarchical_name = "t.us2", lifetime = 1 : i32, node_id = 15 : i64, semantic_type = !us2}> {}
        talos.sv.symbol.variable @uu2 <{hierarchical_name = "t.uu2", lifetime = 1 : i32, node_id = 16 : i64, semantic_type = !uu2}> {}
        talos.sv.symbol.variable @v80 <{hierarchical_name = "t.v80", lifetime = 1 : i32, node_id = 20 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.variable @v144 <{hierarchical_name = "t.v144", lifetime = 1 : i32, node_id = 21 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.variable @ps4 <{hierarchical_name = "t.ps4", lifetime = 1 : i32, node_id = 22 : i64, semantic_type = !ps4}> {}
        talos.sv.symbol.variable @pu4 <{hierarchical_name = "t.pu4", lifetime = 1 : i32, node_id = 23 : i64, semantic_type = !pu4}> {}
        talos.sv.symbol.variable @ua4 <{hierarchical_name = "t.ua4", lifetime = 1 : i32, node_id = 24 : i64, semantic_type = !ua4}> {}
        talos.sv.symbol.variable @us4 <{hierarchical_name = "t.us4", lifetime = 1 : i32, node_id = 25 : i64, semantic_type = !us4}> {}
        talos.sv.symbol.variable @uu4 <{hierarchical_name = "t.uu4", lifetime = 1 : i32, node_id = 26 : i64, semantic_type = !uu4}> {}
        // 2-state drivers: zero warnings.
        talos.sv.symbol.net @t_b80 <{hierarchical_name = "t.tb80", is_implicit = false, net_kind = 8 : i32, node_id = 30 : i64, semantic_type = !l80}> { talos.sv.expression.conversion <{node_id = 50 : i64, semantic_type = !l80}> { talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "t.b80", referenced_symbol = @b80, semantic_type = !b80}> {} } }
        talos.sv.symbol.net @t_b144 <{hierarchical_name = "t.tb144", is_implicit = false, net_kind = 8 : i32, node_id = 31 : i64, semantic_type = !l144}> { talos.sv.expression.conversion <{node_id = 52 : i64, semantic_type = !l144}> { talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "t.b144", referenced_symbol = @b144, semantic_type = !b144}> {} } }
        talos.sv.symbol.net @t_ps2 <{hierarchical_name = "t.tps2", is_implicit = false, net_kind = 8 : i32, node_id = 32 : i64, semantic_type = !ps4}> { talos.sv.expression.conversion <{node_id = 54 : i64, semantic_type = !ps4}> { talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "t.ps2", referenced_symbol = @ps2, semantic_type = !ps2}> {} } }
        talos.sv.symbol.net @t_pu2 <{hierarchical_name = "t.tpu2", is_implicit = false, net_kind = 8 : i32, node_id = 33 : i64, semantic_type = !l4}> { talos.sv.expression.conversion <{node_id = 56 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "t.pu2", referenced_symbol = @pu2, semantic_type = !pu2}> {} } }
        talos.sv.symbol.net @t_ua2 <{hierarchical_name = "t.tua2", is_implicit = false, net_kind = 8 : i32, node_id = 34 : i64, semantic_type = !l4}> { talos.sv.expression.conversion <{node_id = 58 : i64, semantic_type = !l4}> { talos.sv.expression.element_select <{node_id = 59 : i64, semantic_type = !b4}> { talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "t.ua2", referenced_symbol = @ua2, semantic_type = !ua2}> {} talos.sv.expression.integer_literal <{constant_value = "0", node_id = 61 : i64, semantic_type = !i32}> {} } } }
        talos.sv.symbol.net @t_us2 <{hierarchical_name = "t.tus2", is_implicit = false, net_kind = 8 : i32, node_id = 35 : i64, semantic_type = !l4}> { talos.sv.expression.conversion <{node_id = 62 : i64, semantic_type = !l4}> { talos.sv.expression.member_access <{node_id = 63 : i64, referenced_path = "t.x", referenced_symbol = @fx0, semantic_type = !b4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} { talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.us2", referenced_symbol = @us2, semantic_type = !us2}> {} } } }
        talos.sv.symbol.net @t_uu2 <{hierarchical_name = "t.tuu2", is_implicit = false, net_kind = 8 : i32, node_id = 36 : i64, semantic_type = !l4}> { talos.sv.expression.conversion <{node_id = 65 : i64, semantic_type = !l4}> { talos.sv.expression.member_access <{node_id = 66 : i64, referenced_path = "t.x", referenced_symbol = @fx2, semantic_type = !b4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} { talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "t.uu2", referenced_symbol = @uu2, semantic_type = !uu2}> {} } } }
        // 4-state opaque drivers: one warning each.
        // expected-warning @below {{with --two-state, a z from 't.v80' drives this pulled net to 0}}
        talos.sv.symbol.net @t_v80 <{hierarchical_name = "t.tv80", is_implicit = false, net_kind = 8 : i32, node_id = 40 : i64, semantic_type = !l80}> { talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "t.v80", referenced_symbol = @v80, semantic_type = !l80}> {} }
        // expected-warning @below {{with --two-state, a z from 't.v144' drives this pulled net to 0}}
        talos.sv.symbol.net @t_v144 <{hierarchical_name = "t.tv144", is_implicit = false, net_kind = 8 : i32, node_id = 41 : i64, semantic_type = !l144}> { talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "t.v144", referenced_symbol = @v144, semantic_type = !l144}> {} }
        // expected-warning @below {{with --two-state, a z from 't.ps4' drives this pulled net to 0}}
        talos.sv.symbol.net @t_ps4 <{hierarchical_name = "t.tps4", is_implicit = false, net_kind = 8 : i32, node_id = 42 : i64, semantic_type = !ps4}> { talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "t.ps4", referenced_symbol = @ps4, semantic_type = !ps4}> {} }
        // expected-warning @below {{with --two-state, a z from 't.pu4' drives this pulled net to 0}}
        talos.sv.symbol.net @t_pu4 <{hierarchical_name = "t.tpu4", is_implicit = false, net_kind = 8 : i32, node_id = 43 : i64, semantic_type = !l4}> { talos.sv.expression.conversion <{node_id = 73 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "t.pu4", referenced_symbol = @pu4, semantic_type = !pu4}> {} } }
        // expected-warning @below {{with --two-state, a z from 't.ua4' drives this pulled net to 0}}
        talos.sv.symbol.net @t_ua4 <{hierarchical_name = "t.tua4", is_implicit = false, net_kind = 8 : i32, node_id = 44 : i64, semantic_type = !l4}> { talos.sv.expression.element_select <{node_id = 75 : i64, semantic_type = !l4}> { talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "t.ua4", referenced_symbol = @ua4, semantic_type = !ua4}> {} talos.sv.expression.integer_literal <{constant_value = "0", node_id = 77 : i64, semantic_type = !i32}> {} } }
        // expected-warning @below {{with --two-state, a z from 't.us4' drives this pulled net to 0}}
        talos.sv.symbol.net @t_us4 <{hierarchical_name = "t.tus4", is_implicit = false, net_kind = 8 : i32, node_id = 45 : i64, semantic_type = !l4}> { talos.sv.expression.member_access <{node_id = 78 : i64, referenced_path = "t.x", referenced_symbol = @fx1, semantic_type = !l4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} { talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "t.us4", referenced_symbol = @us4, semantic_type = !us4}> {} } }
        // expected-warning @below {{with --two-state, a z from 't.uu4' drives this pulled net to 0}}
        talos.sv.symbol.net @t_uu4 <{hierarchical_name = "t.tuu4", is_implicit = false, net_kind = 8 : i32, node_id = 46 : i64, semantic_type = !l4}> { talos.sv.expression.member_access <{node_id = 80 : i64, referenced_path = "t.x", referenced_symbol = @fx3, semantic_type = !l4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} { talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "t.uu4", referenced_symbol = @uu4, semantic_type = !uu4}> {} } }
        // Wide exact masks (>64b and >128b): 2 banks, no warning.
        talos.sv.symbol.net @e80 <{hierarchical_name = "t.e80", is_implicit = false, net_kind = 8 : i32, node_id = 47 : i64, semantic_type = !l80}> { talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 82 : i64, semantic_type = !l80}> { talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "t.e", referenced_symbol = @e, semantic_type = !b1}> {} talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "t.v80", referenced_symbol = @v80, semantic_type = !l80}> {} talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "80'b0", node_id = 85 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'hzzzzzzzzzzzzzzzzzzzz", unbased_literal_spelling = "'z"} {} } }
        talos.sv.symbol.net @e144 <{hierarchical_name = "t.e144", is_implicit = false, net_kind = 8 : i32, node_id = 48 : i64, semantic_type = !l144}> { talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 86 : i64, semantic_type = !l144}> { talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "t.e", referenced_symbol = @e, semantic_type = !b1}> {} talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "t.v144", referenced_symbol = @v144, semantic_type = !l144}> {} talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "144'b0", node_id = 89 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'hzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", unbased_literal_spelling = "'z"} {} } }
      }
    }
  }
}
