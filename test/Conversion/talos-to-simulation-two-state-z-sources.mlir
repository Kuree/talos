// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --implicit-check-not=warning:
// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0 vpi=full' 2>&1 | FileCheck %s --check-prefix=VPIFULL

// Exhaustive MLIR tests for the design-level z-source rule (HighZMasks) and
// type coverage across packed/unpacked arrays, structs, unions, 2-state and
// 4-state types, and widths <=64, >64, and >128 bits.

// 1. No z source: casez/?, ==?/?, inside/?, pattern.constant/?, string "z?=%d",
// constant-on bufif1/tranif1, clean resolution function, 2-state DPI import,
// 2-state $value$plusargs/$readmemh/$sscanf/$fread, undriven 2-state wire,
// fully driven padded 4-state unpacked array -> ZERO warnings without VPI
// writes; warns under --vpi=full.
// CHECK-LABEL: simulation.design
// CHECK-NOT: warning:
// VPIFULL: warning: with --two-state, a z from 'top.v' drives this pulled net to 0

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!b4 = !talos.ranged_packed_array<3 : 0 x !b1>
!uarr4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
!uarr2 = !talos.ranged_unpacked_array<0 : 1 x !b4>
!str5 = !talos.ranged_packed_array<39 : 0 x !b1>
!str2 = !talos.ranged_packed_array<15 : 0 x !b1>
!str1 = !talos.ranged_packed_array<7 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !b4}> {}
        talos.sv.symbol.variable @m2 <{hierarchical_name = "top.m2", lifetime = 1 : i32, name = "m2", node_id = 7 : i64, semantic_type = !uarr2}> {}
        talos.sv.symbol.variable @fd <{hierarchical_name = "top.fd", lifetime = 1 : i32, name = "fd", node_id = 8 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.variable @rc <{hierarchical_name = "top.rc", lifetime = 1 : i32, name = "rc", node_id = 9 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 10 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @w2 <{hierarchical_name = "top.w2", is_implicit = false, name = "w2", net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !b4}> {}
        talos.sv.symbol.net @wg <{hierarchical_name = "top.wg", is_implicit = false, name = "wg", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @ws <{hierarchical_name = "top.ws", is_implicit = false, name = "ws", net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @ua <{hierarchical_name = "top.ua", is_implicit = false, name = "ua", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !uarr4}> {}
        // Clean resolution function (no z).
        talos.sv.symbol.subroutine @resclean <{hierarchical_name = "top.resclean", name = "resclean", node_id = 15 : i64, return_variable_path = "top.resclean.resclean", return_variable_symbol = @root::@top::@body::@resclean::@rv, semantic_type = !talos.subroutine<(!talos.dynarray<!l1>) -> !l1, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 16 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 17 : i64, semantic_type = !l1}> {}
          }
          talos.sv.symbol.formal_argument @a <{direction = 0 : i32, hierarchical_name = "top.resclean.a", name = "a", node_id = 18 : i64, semantic_type = !talos.dynarray<!l1>}> {}
          talos.sv.symbol.variable @rv <{hierarchical_name = "top.resclean.resclean", is_compiler_generated, name = "resclean", node_id = 19 : i64, semantic_type = !l1}> {}
        }
        talos.sv.type.net_type @ntclean <{data_type = !l1, hierarchical_name = "top.ntclean", is_builtin = false, name = "ntclean", net_kind = 14 : i32, node_id = 20 : i64, resolution_function_path = "top.resclean", resolution_function_symbol = @root::@top::@body::@resclean, semantic_type = !l1}> {}
        talos.sv.symbol.net @nc <{hierarchical_name = "top.nc", is_implicit = false, name = "nc", net_kind = 14 : i32, nettype_path = "top.ntclean", nettype_symbol = @root::@top::@body::@ntclean, node_id = 21 : i64, resolution_function_path = "top.resclean", resolution_function_symbol = @root::@top::@body::@resclean, semantic_type = !l1}> {}
        // 2-state DPI import (cannot introduce z).
        talos.sv.symbol.subroutine @dpi2 <{dpi_c_identifier = "dpi2", hierarchical_name = "top.dpi2", is_dpi_import, name = "dpi2", node_id = 22 : i64, semantic_type = !talos.subroutine<(!l4) -> !i32, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @a0 <{direction = 0 : i32, hierarchical_name = "top.dpi2.a0", name = "a0", node_id = 23 : i64, semantic_type = !l4}> {}
        }
        // Permanently enabled bufif1 and tranif1 (control = 1'b1) cannot release;
        // ws is covered through the always-on tranif1 to wg.
        talos.sv.symbol.primitive_instance @g1 <{hierarchical_name = "top.g1", name = "g1", node_id = 24 : i64}> attributes {primitive_name = "bufif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.wg", referenced_symbol = @root::@top::@body::@wg, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 27 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 28 : i64, semantic_type = !l1}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 29 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.primitive_instance @sw1 <{hierarchical_name = "top.sw1", name = "sw1", node_id = 30 : i64}> attributes {primitive_name = "tranif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.wg", referenced_symbol = @root::@top::@body::@wg, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 33 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.ws", referenced_symbol = @root::@top::@body::@ws, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 36 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 37 : i64, semantic_type = !l1}> {}
        }
        // Fully driven unpacked array net (both elements covered despite storage padding).
        talos.sv.symbol.continuous_assign @ua0 <{hierarchical_name = "top", node_id = 38 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !l4}> {
            talos.sv.expression.element_select <{node_id = 40 : i64, semantic_type = !l4}> {
              talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !uarr4}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 42 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "4'b0101", node_id = 43 : i64, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.continuous_assign @ua1 <{hierarchical_name = "top", node_id = 44 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !l4}> {
            talos.sv.expression.element_select <{node_id = 46 : i64, semantic_type = !l4}> {
              talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !uarr4}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 48 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "4'b1010", node_id = 49 : i64, semantic_type = !l4}> {}
          }
        }
        // Pulled net driven by 4-state variable v.
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.statement_block @pblk <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 54 : i64}> {}
        // casez/?, pattern_case/?, ==?/?, inside/?, string "z?=%d", 2-state system calls.
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 55 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 56 : i64}> {
            talos.sv.statement.case <{check_kind = 0 : i32, condition_kind = 2 : i32, has_default = true, item_count = 1 : i64, item_label_counts = array<i64: 1>, node_id = 57 : i64}> {
              talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
              talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 59 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1???"} {}
              talos.sv.statement.empty <{node_id = 60 : i64}> {}
              talos.sv.statement.empty <{node_id = 61 : i64}> {}
            }
            talos.sv.statement.pattern_case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = false, item_count = 1 : i64, item_filter_flags = array<i64: 0>, node_id = 62 : i64}> {
              talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
              talos.sv.pattern.constant <{node_id = 64 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 65 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1zzz"} {}
              }
              talos.sv.statement.block <{block_symbol = @root::@top::@body::@pblk, node_id = 66 : i64}> {
                talos.sv.statement.empty <{node_id = 67 : i64}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
              talos.sv.expression.binary_op <{node_id = 69 : i64, operator_kind = 17 : i32, semantic_type = !l1}> {
                talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 71 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1?z0"} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
              talos.sv.expression.inside <{item_count = 1 : i64, node_id = 73 : i64, semantic_type = !l1}> {
                talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
                talos.sv.expression.integer_literal <{constant_value = "4'b1000", node_id = 75 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b1?0?"} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 77 : i64, semantic_type = !i32}> {
                talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$value$plusargs", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 79 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.string_literal <{constant_value = "z?=%d", node_id = 80 : i64, semantic_type = !str5}> {}
                  talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !b4}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 82 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 83 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.string_literal <{constant_value = "f", node_id = 84 : i64, semantic_type = !str1}> {}
                talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.m2", referenced_symbol = @root::@top::@body::@m2, semantic_type = !uarr2}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, semantic_type = !i32}> {
                talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
                talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$sscanf", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 89 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.string_literal <{constant_value = "1", node_id = 90 : i64, semantic_type = !str1}> {}
                  talos.sv.expression.string_literal <{constant_value = "%d", node_id = 91 : i64, semantic_type = !str2}> {}
                  talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !b4}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 93 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 94 : i64, semantic_type = !i32}> {
                talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$fread", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 96 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !b4}> {}
                  talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.fd", referenced_symbol = @root::@top::@body::@fd, semantic_type = !i32}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 2. Form 1: ? literal outside case items/patterns -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !l4}> {
          talos.sv.expression.integer_literal <{constant_value = "4'b1001", node_id = 7 : i64, semantic_type = !l4}> attributes {two_state_pattern = "4'b10?1"} {}
        }
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
      }
    }
  }
}

// -----

// 3. Form 2a: gate that can release (bufif1 with variable control) -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @w <{hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @g <{hierarchical_name = "top.g", name = "g", node_id = 9 : i64}> attributes {primitive_name = "bufif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.w", referenced_symbol = @root::@top::@body::@w, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 12 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 13 : i64, semantic_type = !l1}> {}
          talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 15 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 4. Form 2b: switch that can release (tranif1 with variable control) -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l1}> {
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 8 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.net @b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !l1}> {
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 10 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @sw <{hierarchical_name = "top.sw", name = "sw", node_id = 12 : i64}> attributes {primitive_name = "tranif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 15 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 18 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 5. Form 2c: highz0 drive strength -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @w <{drive_strength0 = 4 : i32, drive_strength1 = 1 : i32, hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> {
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 6. Form 3: partly driven 4-state unpacked array net -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!uarr4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @ua <{hierarchical_name = "top.ua", is_implicit = false, name = "ua", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !uarr4}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ua0 <{hierarchical_name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !l4}> {
            talos.sv.expression.element_select <{node_id = 10 : i64, semantic_type = !l4}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !uarr4}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 12 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "4'b0101", node_id = 13 : i64, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 14 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
      }
    }
  }
}

// -----

// 7. Form 4: resolution function with z -> warns.
// CHECK: warning: with --two-state, a z from 'top.s' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @resz <{hierarchical_name = "top.resz", name = "resz", node_id = 5 : i64, return_variable_path = "top.resz.resz", return_variable_symbol = @root::@top::@body::@resz::@rv, semantic_type = !talos.subroutine<(!talos.dynarray<!l1>) -> !l1, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 6 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
          }
          talos.sv.symbol.formal_argument @a <{direction = 0 : i32, hierarchical_name = "top.resz.a", name = "a", node_id = 8 : i64, semantic_type = !talos.dynarray<!l1>}> {}
          talos.sv.symbol.variable @rv <{hierarchical_name = "top.resz.resz", is_compiler_generated, name = "resz", node_id = 9 : i64, semantic_type = !l1}> {}
        }
        talos.sv.type.net_type @ntz <{data_type = !l1, hierarchical_name = "top.ntz", is_builtin = false, name = "ntz", net_kind = 14 : i32, node_id = 10 : i64, resolution_function_path = "top.resz", resolution_function_symbol = @root::@top::@body::@resz, semantic_type = !l1}> {}
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 11 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s <{hierarchical_name = "top.s", is_implicit = false, name = "s", net_kind = 14 : i32, nettype_path = "top.ntz", nettype_symbol = @root::@top::@body::@ntz, node_id = 12 : i64, resolution_function_path = "top.resz", resolution_function_symbol = @root::@top::@body::@resz, semantic_type = !l1}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 13 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @c0 <{hierarchical_name = "top", node_id = 14 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !l1}> {}
            talos.sv.expression.conversion <{node_id = 17 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c1 <{hierarchical_name = "top", node_id = 19 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 8. Form 5a: DPI import returning 4-state logic -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @dpi4 <{dpi_c_identifier = "dpi4", hierarchical_name = "top.dpi4", is_dpi_import, name = "dpi4", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !l1, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 9. Form 5b: DPI import with output 4-state argument -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @dpi_out <{dpi_c_identifier = "dpi_out", hierarchical_name = "top.dpi_out", is_dpi_import, name = "dpi_out", node_id = 5 : i64, semantic_type = !talos.subroutine<(!l1) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {}
          talos.sv.symbol.formal_argument @x <{direction = 1 : i32, hierarchical_name = "top.dpi_out.x", name = "x", node_id = 7 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 10. Form 5c: DPI export with input 4-state argument -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @dpi_exp <{default_lifetime = 1 : i32, dpi_export_c_identifier = "dpi_exp", hierarchical_name = "top.dpi_exp", name = "dpi_exp", node_id = 5 : i64, semantic_type = !talos.subroutine<(!l1) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {}
          talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.dpi_exp.x", lifetime = 1 : i32, name = "x", node_id = 7 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}

// -----

// 11. Form 6a: $readmemh into 4-state array -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!uarr4 = !talos.ranged_unpacked_array<0 : 1 x !l4>
!str = !talos.ranged_packed_array<7 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 6 : i64, semantic_type = !uarr4}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
              talos.sv.expression.string_literal <{constant_value = "f", node_id = 15 : i64, semantic_type = !str}> {}
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.m", referenced_symbol = @root::@top::@body::@m, semantic_type = !uarr4}> {}
            }
          }
        }
      }
    }
  }
}

// -----

// 12. Form 6b: $value$plusargs into 4-state logic -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!str = !talos.ranged_packed_array<31 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @rc <{hierarchical_name = "top.rc", lifetime = 1 : i32, name = "rc", node_id = 6 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !i32}> {
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$value$plusargs", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                talos.sv.expression.string_literal <{constant_value = "v=%b", node_id = 17 : i64, semantic_type = !str}> {}
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 13. Form 6c: $sscanf into 4-state logic -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!str = !talos.ranged_packed_array<15 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @rc <{hierarchical_name = "top.rc", lifetime = 1 : i32, name = "rc", node_id = 6 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !i32}> {
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
              talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$sscanf", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                talos.sv.expression.string_literal <{constant_value = "1z", node_id = 17 : i64, semantic_type = !str}> {}
                talos.sv.expression.string_literal <{constant_value = "%b", node_id = 18 : i64, semantic_type = !str}> {}
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 14. Form 6d: $fscanf into 4-state logic -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!str = !talos.ranged_packed_array<15 : 0 x !b1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @fd <{hierarchical_name = "top.fd", lifetime = 1 : i32, name = "fd", node_id = 6 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.variable @rc <{hierarchical_name = "top.rc", lifetime = 1 : i32, name = "rc", node_id = 7 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !i32}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
              talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$fscanf", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.fd", referenced_symbol = @root::@top::@body::@fd, semantic_type = !i32}> {}
                talos.sv.expression.string_literal <{constant_value = "%b", node_id = 19 : i64, semantic_type = !str}> {}
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 15. Form 6e: $fread into 4-state logic -> warns.
// CHECK: warning: with --two-state, a z from 'top.v' drives this pulled net to 0
// CHECK-LABEL: simulation.design

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.variable @fd <{hierarchical_name = "top.fd", lifetime = 1 : i32, name = "fd", node_id = 6 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.variable @rc <{hierarchical_name = "top.rc", lifetime = 1 : i32, name = "rc", node_id = 7 : i64, semantic_type = !i32}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l4}> {}
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !i32}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.rc", referenced_symbol = @root::@top::@body::@rc, semantic_type = !i32}> {}
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$fread", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !i32, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l4}> {}
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.fd", referenced_symbol = @root::@top::@body::@fd, semantic_type = !i32}> {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 16. Type coverage in a design with a z source:
// - 2-state packed array (4b, 80b >64b, 144b >128b), packed struct, packed
//   union, unpacked array element, unpacked struct field, unpacked union field
//   emit ZERO warnings.
// - 4-state packed array (80b >64b, 144b >128b), packed struct, packed union,
//   unpacked array element, unpacked struct field, unpacked union field each
//   warn once when opaque, and get exact 2-bank masks when ?: with 'z.
// CHECK: warning: with --two-state, a z from 'top.v80' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.v144' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.ps4' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.pu4' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.ua4' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.us4' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.uu4' drives this pulled net to 0
// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl {{.*}} hierarchy "top.t_exact80" {{.*}}simulation.strength_bank = 0
// CHECK: simulation.driver.decl {{.*}} hierarchy "top.t_exact80" {{.*}}simulation.strength_bank = 1
// CHECK: simulation.driver.decl {{.*}} hierarchy "top.t_exact144" {{.*}}simulation.strength_bank = 0
// CHECK: simulation.driver.decl {{.*}} hierarchy "top.t_exact144" {{.*}}simulation.strength_bank = 1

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
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.unpacked_struct_type @tus2 <{hierarchical_name = "top", node_id = 200 : i64, semantic_type = !us2}> {
          talos.sv.symbol.field @fx <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.x", name = "x", node_id = 201 : i64, semantic_type = !b4}> {}
        }
        talos.sv.type.unpacked_struct_type @tus4 <{hierarchical_name = "top", node_id = 202 : i64, semantic_type = !us4}> {
          talos.sv.symbol.field @fx <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.x", name = "x", node_id = 203 : i64, semantic_type = !l4}> {}
        }
        talos.sv.type.unpacked_union_type @tuu2 <{hierarchical_name = "top", node_id = 204 : i64, semantic_type = !uu2}> {
          talos.sv.symbol.field @fx <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.x", name = "x", node_id = 205 : i64, semantic_type = !b4}> {}
        }
        talos.sv.type.unpacked_union_type @tuu4 <{hierarchical_name = "top", node_id = 206 : i64, semantic_type = !uu4}> {
          talos.sv.symbol.field @fx <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.x", name = "x", node_id = 207 : i64, semantic_type = !l4}> {}
        }
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @zsrc <{hierarchical_name = "top.zsrc", lifetime = 1 : i32, name = "zsrc", node_id = 6 : i64, semantic_type = !l1}> {
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 7 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
        }
        talos.sv.symbol.variable @b80 <{hierarchical_name = "top.b80", lifetime = 1 : i32, name = "b80", node_id = 10 : i64, semantic_type = !b80}> {}
        talos.sv.symbol.variable @b144 <{hierarchical_name = "top.b144", lifetime = 1 : i32, name = "b144", node_id = 11 : i64, semantic_type = !b144}> {}
        talos.sv.symbol.variable @ps2 <{hierarchical_name = "top.ps2", lifetime = 1 : i32, name = "ps2", node_id = 12 : i64, semantic_type = !ps2}> {}
        talos.sv.symbol.variable @pu2 <{hierarchical_name = "top.pu2", lifetime = 1 : i32, name = "pu2", node_id = 13 : i64, semantic_type = !pu2}> {}
        talos.sv.symbol.variable @ua2 <{hierarchical_name = "top.ua2", lifetime = 1 : i32, name = "ua2", node_id = 14 : i64, semantic_type = !ua2}> {}
        talos.sv.symbol.variable @us2 <{hierarchical_name = "top.us2", lifetime = 1 : i32, name = "us2", node_id = 15 : i64, semantic_type = !us2}> {}
        talos.sv.symbol.variable @uu2 <{hierarchical_name = "top.uu2", lifetime = 1 : i32, name = "uu2", node_id = 16 : i64, semantic_type = !uu2}> {}
        talos.sv.symbol.variable @v80 <{hierarchical_name = "top.v80", lifetime = 1 : i32, name = "v80", node_id = 20 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.variable @v144 <{hierarchical_name = "top.v144", lifetime = 1 : i32, name = "v144", node_id = 21 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.variable @ps4 <{hierarchical_name = "top.ps4", lifetime = 1 : i32, name = "ps4", node_id = 22 : i64, semantic_type = !ps4}> {}
        talos.sv.symbol.variable @pu4 <{hierarchical_name = "top.pu4", lifetime = 1 : i32, name = "pu4", node_id = 23 : i64, semantic_type = !pu4}> {}
        talos.sv.symbol.variable @ua4 <{hierarchical_name = "top.ua4", lifetime = 1 : i32, name = "ua4", node_id = 24 : i64, semantic_type = !ua4}> {}
        talos.sv.symbol.variable @us4 <{hierarchical_name = "top.us4", lifetime = 1 : i32, name = "us4", node_id = 25 : i64, semantic_type = !us4}> {}
        talos.sv.symbol.variable @uu4 <{hierarchical_name = "top.uu4", lifetime = 1 : i32, name = "uu4", node_id = 26 : i64, semantic_type = !uu4}> {}
        talos.sv.symbol.net @t_b80 <{hierarchical_name = "top.t_b80", is_implicit = false, name = "t_b80", net_kind = 8 : i32, node_id = 30 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @t_b144 <{hierarchical_name = "top.t_b144", is_implicit = false, name = "t_b144", net_kind = 8 : i32, node_id = 31 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.net @t_ps2 <{hierarchical_name = "top.t_ps2", is_implicit = false, name = "t_ps2", net_kind = 8 : i32, node_id = 32 : i64, semantic_type = !ps4}> {}
        talos.sv.symbol.net @t_pu2 <{hierarchical_name = "top.t_pu2", is_implicit = false, name = "t_pu2", net_kind = 8 : i32, node_id = 33 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_ua2 <{hierarchical_name = "top.t_ua2", is_implicit = false, name = "t_ua2", net_kind = 8 : i32, node_id = 34 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_us2 <{hierarchical_name = "top.t_us2", is_implicit = false, name = "t_us2", net_kind = 8 : i32, node_id = 35 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_uu2 <{hierarchical_name = "top.t_uu2", is_implicit = false, name = "t_uu2", net_kind = 8 : i32, node_id = 36 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_v80 <{hierarchical_name = "top.t_v80", is_implicit = false, name = "t_v80", net_kind = 8 : i32, node_id = 40 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @t_v144 <{hierarchical_name = "top.t_v144", is_implicit = false, name = "t_v144", net_kind = 8 : i32, node_id = 41 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.net @t_ps4 <{hierarchical_name = "top.t_ps4", is_implicit = false, name = "t_ps4", net_kind = 8 : i32, node_id = 42 : i64, semantic_type = !ps4}> {}
        talos.sv.symbol.net @t_pu4 <{hierarchical_name = "top.t_pu4", is_implicit = false, name = "t_pu4", net_kind = 8 : i32, node_id = 43 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_ua4 <{hierarchical_name = "top.t_ua4", is_implicit = false, name = "t_ua4", net_kind = 8 : i32, node_id = 44 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_us4 <{hierarchical_name = "top.t_us4", is_implicit = false, name = "t_us4", net_kind = 8 : i32, node_id = 45 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_uu4 <{hierarchical_name = "top.t_uu4", is_implicit = false, name = "t_uu4", net_kind = 8 : i32, node_id = 46 : i64, semantic_type = !l4}> {}
        talos.sv.symbol.net @t_exact80 <{hierarchical_name = "top.t_exact80", is_implicit = false, name = "t_exact80", net_kind = 8 : i32, node_id = 47 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @t_exact144 <{hierarchical_name = "top.t_exact144", is_implicit = false, name = "t_exact144", net_kind = 8 : i32, node_id = 48 : i64, semantic_type = !l144}> {}
        // 2-state drivers: zero warnings.
        talos.sv.symbol.continuous_assign @c1 <{hierarchical_name = "top", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.t_b80", referenced_symbol = @root::@top::@body::@t_b80, semantic_type = !l80}> {}
            talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !l80}> {
              talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.b80", referenced_symbol = @root::@top::@body::@b80, semantic_type = !b80}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c2 <{hierarchical_name = "top", node_id = 55 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.t_b144", referenced_symbol = @root::@top::@body::@t_b144, semantic_type = !l144}> {}
            talos.sv.expression.conversion <{node_id = 58 : i64, semantic_type = !l144}> {
              talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.b144", referenced_symbol = @root::@top::@body::@b144, semantic_type = !b144}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c3 <{hierarchical_name = "top", node_id = 60 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !ps4}> {
            talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.t_ps2", referenced_symbol = @root::@top::@body::@t_ps2, semantic_type = !ps4}> {}
            talos.sv.expression.conversion <{node_id = 63 : i64, semantic_type = !ps4}> {
              talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.ps2", referenced_symbol = @root::@top::@body::@ps2, semantic_type = !ps2}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c4 <{hierarchical_name = "top", node_id = 65 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 66 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.t_pu2", referenced_symbol = @root::@top::@body::@t_pu2, semantic_type = !l4}> {}
            talos.sv.expression.conversion <{node_id = 68 : i64, semantic_type = !l4}> {
              talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.pu2", referenced_symbol = @root::@top::@body::@pu2, semantic_type = !pu2}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c5 <{hierarchical_name = "top", node_id = 70 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.t_ua2", referenced_symbol = @root::@top::@body::@t_ua2, semantic_type = !l4}> {}
            talos.sv.expression.conversion <{node_id = 73 : i64, semantic_type = !l4}> {
              talos.sv.expression.element_select <{node_id = 74 : i64, semantic_type = !b4}> {
                talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.ua2", referenced_symbol = @root::@top::@body::@ua2, semantic_type = !ua2}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 76 : i64, semantic_type = !i32}> {}
              }
            }
          }
        }
        talos.sv.symbol.continuous_assign @c6 <{hierarchical_name = "top", node_id = 77 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 78 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.t_us2", referenced_symbol = @root::@top::@body::@t_us2, semantic_type = !l4}> {}
            talos.sv.expression.conversion <{node_id = 80 : i64, semantic_type = !l4}> {
              talos.sv.expression.member_access <{node_id = 81 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@tus2::@fx, semantic_type = !b4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.us2", referenced_symbol = @root::@top::@body::@us2, semantic_type = !us2}> {}
              }
            }
          }
        }
        talos.sv.symbol.continuous_assign @c7 <{hierarchical_name = "top", node_id = 83 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 84 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.t_uu2", referenced_symbol = @root::@top::@body::@t_uu2, semantic_type = !l4}> {}
            talos.sv.expression.conversion <{node_id = 86 : i64, semantic_type = !l4}> {
              talos.sv.expression.member_access <{node_id = 87 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@tuu2::@fx, semantic_type = !b4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.uu2", referenced_symbol = @root::@top::@body::@uu2, semantic_type = !uu2}> {}
              }
            }
          }
        }
        // 4-state opaque drivers: one warning each.
        talos.sv.symbol.continuous_assign @d1 <{hierarchical_name = "top", node_id = 90 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 91 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.t_v80", referenced_symbol = @root::@top::@body::@t_v80, semantic_type = !l80}> {}
            talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.v80", referenced_symbol = @root::@top::@body::@v80, semantic_type = !l80}> {}
          }
        }
        talos.sv.symbol.continuous_assign @d2 <{hierarchical_name = "top", node_id = 94 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 95 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.t_v144", referenced_symbol = @root::@top::@body::@t_v144, semantic_type = !l144}> {}
            talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.v144", referenced_symbol = @root::@top::@body::@v144, semantic_type = !l144}> {}
          }
        }
        talos.sv.symbol.continuous_assign @d3 <{hierarchical_name = "top", node_id = 98 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 99 : i64, semantic_type = !ps4}> {
            talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "top.t_ps4", referenced_symbol = @root::@top::@body::@t_ps4, semantic_type = !ps4}> {}
            talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.ps4", referenced_symbol = @root::@top::@body::@ps4, semantic_type = !ps4}> {}
          }
        }
        talos.sv.symbol.continuous_assign @d4 <{hierarchical_name = "top", node_id = 102 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 103 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "top.t_pu4", referenced_symbol = @root::@top::@body::@t_pu4, semantic_type = !l4}> {}
            talos.sv.expression.conversion <{node_id = 105 : i64, semantic_type = !l4}> {
              talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.pu4", referenced_symbol = @root::@top::@body::@pu4, semantic_type = !pu4}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @d5 <{hierarchical_name = "top", node_id = 107 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 108 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.t_ua4", referenced_symbol = @root::@top::@body::@t_ua4, semantic_type = !l4}> {}
            talos.sv.expression.element_select <{node_id = 110 : i64, semantic_type = !l4}> {
              talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "top.ua4", referenced_symbol = @root::@top::@body::@ua4, semantic_type = !ua4}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 112 : i64, semantic_type = !i32}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @d6 <{hierarchical_name = "top", node_id = 113 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 114 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.t_us4", referenced_symbol = @root::@top::@body::@t_us4, semantic_type = !l4}> {}
            talos.sv.expression.member_access <{node_id = 116 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@tus4::@fx, semantic_type = !l4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.us4", referenced_symbol = @root::@top::@body::@us4, semantic_type = !us4}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @d7 <{hierarchical_name = "top", node_id = 118 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 119 : i64, semantic_type = !l4}> {
            talos.sv.expression.named_value <{node_id = 120 : i64, referenced_path = "top.t_uu4", referenced_symbol = @root::@top::@body::@t_uu4, semantic_type = !l4}> {}
            talos.sv.expression.member_access <{node_id = 121 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@tuu4::@fx, semantic_type = !l4}> attributes {field_ordinal = 0 : i64, member_name = "x", packed_offset = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "top.uu4", referenced_symbol = @root::@top::@body::@uu4, semantic_type = !uu4}> {}
            }
          }
        }
        // Wide exact masks (>64b and >128b): 2 banks, no warning.
        talos.sv.symbol.continuous_assign @e1 <{hierarchical_name = "top", node_id = 123 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 124 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.t_exact80", referenced_symbol = @root::@top::@body::@t_exact80, semantic_type = !l80}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 126 : i64, semantic_type = !l80}> {
              talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !b1}> {}
              talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "top.v80", referenced_symbol = @root::@top::@body::@v80, semantic_type = !l80}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "80'b0", node_id = 129 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'hzzzzzzzzzzzzzzzzzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @e2 <{hierarchical_name = "top", node_id = 130 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 131 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 132 : i64, referenced_path = "top.t_exact144", referenced_symbol = @root::@top::@body::@t_exact144, semantic_type = !l144}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 133 : i64, semantic_type = !l144}> {
              talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !b1}> {}
              talos.sv.expression.named_value <{node_id = 135 : i64, referenced_path = "top.v144", referenced_symbol = @root::@top::@body::@v144, semantic_type = !l144}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "144'b0", node_id = 136 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'hzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
      }
    }
  }
}
