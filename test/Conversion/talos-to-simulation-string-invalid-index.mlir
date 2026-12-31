// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 6.16.2, 6.16.3, 6.16.8, 7.10.2.2, 7.10.2.3, 11.5.1. Without --two-state,
// an invalid 4-state index (<=64, >64, >128 bits, packed struct, packed union)
// maps to -1 across brackets, getc, putc, substr, and queue delete/insert,
// even through implicit conversions to int.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!byte = !talos.integral<8, true, false, 7 : 0, byte>
!int = !talos.integral<32, true, false, 31 : 0, int>
!w4 = !talos.ranged_packed_array<3 : 0 x !logic>
!w65 = !talos.ranged_packed_array<64 : 0 x !logic>
!w129 = !talos.ranged_packed_array<128 : 0 x !logic>
!ps = !talos.source_aggregate<"S", true, false, false, false, false, false, 66, 66, 66, 0, [
  {name = "hi", ordinal = 0 : i32, packed_offset = 1 : i64, type = !w65},
  {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bit}]>
!pu = !talos.source_aggregate<"U", true, true, false, false, false, false, 129, 129, 129, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w129},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w129}]>
!str = !talos.string
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 4 : i64, semantic_type = !str}> {}
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @k4 <{hierarchical_name = "top.k4", lifetime = 1 : i32, name = "k4", node_id = 6 : i64, semantic_type = !w4}> {}
        talos.sv.symbol.variable @k65 <{hierarchical_name = "top.k65", lifetime = 1 : i32, name = "k65", node_id = 7 : i64, semantic_type = !w65}> {}
        talos.sv.symbol.variable @k129 <{hierarchical_name = "top.k129", lifetime = 1 : i32, name = "k129", node_id = 8 : i64, semantic_type = !w129}> {}
        talos.sv.symbol.variable @ks <{hierarchical_name = "top.ks", lifetime = 1 : i32, name = "ks", node_id = 9 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.variable @ku <{hierarchical_name = "top.ku", lifetime = 1 : i32, name = "ku", node_id = 10 : i64, semantic_type = !pu}> {}
        talos.sv.symbol.variable @outb <{hierarchical_name = "top.outb", lifetime = 1 : i32, name = "outb", node_id = 11 : i64, semantic_type = !byte}> {}
        talos.sv.symbol.variable @outs <{hierarchical_name = "top.outs", lifetime = 1 : i32, name = "outs", node_id = 12 : i64, semantic_type = !str}> {}

        // Every index converts through 32-bit four-state integer (preserving
        // X/Z through implicit casts to int) and selects -1 when unknown.
        // CHECK-LABEL: simulation.func private @unit_0(
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: %[[I4:.+]] = arith.select %{{.+}}, %{{.+}}, %c-1_i64
        // CHECK: simulation.string.getc %{{.+}}, %[[I4]]
        // CHECK: simulation.logic.extract %{{.+}} from 0 : !simulation.logic<65> -> !simulation.logic<32>
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: %[[I65:.+]] = arith.select %{{.+}}, %{{.+}}, %c-1_i64
        // CHECK: simulation.string.putc %{{.+}}, %[[I65]],
        // CHECK: simulation.logic.extract %{{.+}} from 0 : !simulation.logic<129> -> !simulation.logic<32>
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: %[[I129:.+]] = arith.select %{{.+}}, %{{.+}}, %c-1_i64
        // CHECK: simulation.string.getc %{{.+}}, %[[I129]]
        // CHECK: simulation.logic.extract %{{.+}} from 0 : !simulation.logic<66> -> !simulation.logic<32>
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: %[[IS:.+]] = arith.select %{{.+}}, %{{.+}}, %c-1_i64
        // CHECK: simulation.string.putc %{{.+}}, %[[IS]],
        // CHECK: simulation.logic.extract %{{.+}} from 0 : !simulation.logic<129> -> !simulation.logic<32>
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: %[[IU:.+]] = arith.select %{{.+}}, %{{.+}}, %c-1_i64
        // CHECK: simulation.string.substr %{{.+}}, %[[IU]],
        // CHECK: simulation.logic.extract %{{.+}} from 0 : !simulation.logic<129> -> !simulation.logic<32>
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: %[[IQ:.+]] = arith.select %{{.+}}, %{{.+}}, %c-1_i64
        // CHECK: simulation.queue.delete %{{.+}}[%[[IQ]]]
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 21 : i64}> {
            // s.getc(k4) via implicit conversion to int
            talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !byte}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "getc", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !byte, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.conversion <{node_id = 27 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.k4", referenced_symbol = @r::@top::@body::@k4, semantic_type = !w4}> {}
                  }
                }
              }
            }
            // s.putc(k65, 65) via implicit conversion to int
            talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "putc", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                talos.sv.expression.conversion <{node_id = 32 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.k65", referenced_symbol = @r::@top::@body::@k65, semantic_type = !w65}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "65", node_id = 34 : i64, semantic_type = !byte}> {}
              }
            }
            // s[k129] bracket read (>128 bits)
            talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !byte}> {}
                talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.k129", referenced_symbol = @r::@top::@body::@k129, semantic_type = !w129}> {}
                }
              }
            }
            // s[ks] = 66 bracket write (packed struct >64 bits)
            talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !byte}> {
                talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.conversion <{node_id = 45 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.ks", referenced_symbol = @r::@top::@body::@ks, semantic_type = !ps}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "66", node_id = 47 : i64, semantic_type = !byte}> {}
              }
            }
            // s.substr(ku, 1) (packed union >128 bits)
            talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !str}> {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.outs", referenced_symbol = @r::@top::@body::@outs, semantic_type = !str}> {}
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "substr", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 51 : i64, semantic_type = !str, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.conversion <{node_id = 53 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.ku", referenced_symbol = @r::@top::@body::@ku, semantic_type = !pu}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 55 : i64, semantic_type = !int}> {}
                }
              }
            }
            // q.delete(k129) (>128 bits)
            talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 57 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                talos.sv.expression.conversion <{node_id = 59 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.k129", referenced_symbol = @r::@top::@body::@k129, semantic_type = !w129}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
