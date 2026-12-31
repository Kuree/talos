// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 6.3.1, 6.11.2, 6.16.2, 6.16.3, 6.16.8, 7.4.5, 7.8.4, 7.10.1, 11.5.1.
// Under --two-state, literal X/Z indices stay invalid across packed/unpacked
// arrays (<=64, >64, >128 bits), structs, unions, dynamic arrays, queues,
// strings, and associative arrays (brackets, slices, and methods), whereas a
// call index returns a 2-state value.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!byte = !talos.integral<8, true, false, 7 : 0, byte>
!int = !talos.integral<32, true, false, 31 : 0, int>
!w4 = !talos.ranged_packed_array<3 : 0 x !bit>
!w64 = !talos.ranged_packed_array<63 : 0 x !bit>
!w65 = !talos.ranged_packed_array<64 : 0 x !bit>
!w129 = !talos.ranged_packed_array<128 : 0 x !bit>
!u32 = !talos.ranged_unpacked_array<0 : 1 x !int>
!u65 = !talos.ranged_unpacked_array<0 : 1 x !w65>
!u129 = !talos.ranged_unpacked_array<0 : 1 x !w129>
!dyn = !talos.dynarray<!int>
!queue = !talos.queue<!int, 0>
!str = !talos.string
!pstruct = !talos.source_aggregate<"S", true, false, false, false, false, false, 65, 65, 65, 0, [
  {name = "hi", ordinal = 0 : i32, packed_offset = 1 : i64, type = !w64},
  {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bit}]>
!punion = !talos.source_aggregate<"U", true, true, false, false, false, false, 129, 129, 129, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w129},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w129}]>
!aint = !talos.assoc<!int, !int, false>
!astruct = !talos.assoc<!pstruct, !int, false>
!aunion = !talos.assoc<!punion, !int, false>
!awild = !talos.assoc<!talos.untyped, !int, true>

module attributes {native.two_state} {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.subroutine @ix <{hierarchical_name = "top.ix", name = "ix", node_id = 4 : i64, return_variable_path = "top.ix.ix", return_variable_symbol = @r::@top::@body::@ix::@ret, semantic_type = !talos.subroutine<() -> !w4, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.return <{node_id = 5 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 6 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
          }
          talos.sv.symbol.variable @ret <{hierarchical_name = "top.ix.ix", is_compiler_generated, name = "ix", node_id = 7 : i64, semantic_type = !w4}> {}
        }
        talos.sv.symbol.variable @p4 <{hierarchical_name = "top.p4", lifetime = 1 : i32, name = "p4", node_id = 10 : i64, semantic_type = !w4}> {}
        talos.sv.symbol.variable @p65 <{hierarchical_name = "top.p65", lifetime = 1 : i32, name = "p65", node_id = 11 : i64, semantic_type = !w65}> {}
        talos.sv.symbol.variable @p129 <{hierarchical_name = "top.p129", lifetime = 1 : i32, name = "p129", node_id = 12 : i64, semantic_type = !w129}> {}
        talos.sv.symbol.variable @u32 <{hierarchical_name = "top.u32", lifetime = 1 : i32, name = "u32", node_id = 13 : i64, semantic_type = !u32}> {}
        talos.sv.symbol.variable @u65 <{hierarchical_name = "top.u65", lifetime = 1 : i32, name = "u65", node_id = 14 : i64, semantic_type = !u65}> {}
        talos.sv.symbol.variable @u129 <{hierarchical_name = "top.u129", lifetime = 1 : i32, name = "u129", node_id = 15 : i64, semantic_type = !u129}> {}
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 16 : i64, semantic_type = !dyn}> {}
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 17 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 18 : i64, semantic_type = !str}> {}
        talos.sv.symbol.variable @ai <{hierarchical_name = "top.ai", lifetime = 1 : i32, name = "ai", node_id = 19 : i64, semantic_type = !aint}> {}
        talos.sv.symbol.variable @as <{hierarchical_name = "top.as", lifetime = 1 : i32, name = "as", node_id = 20 : i64, semantic_type = !astruct}> {}
        talos.sv.symbol.variable @au <{hierarchical_name = "top.au", lifetime = 1 : i32, name = "au", node_id = 21 : i64, semantic_type = !aunion}> {}
        talos.sv.symbol.variable @aw <{hierarchical_name = "top.aw", lifetime = 1 : i32, name = "aw", node_id = 22 : i64, semantic_type = !awild}> {}
        talos.sv.symbol.variable @outb <{hierarchical_name = "top.outb", lifetime = 1 : i32, name = "outb", node_id = 23 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @outi <{hierarchical_name = "top.outi", lifetime = 1 : i32, name = "outi", node_id = 24 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @out65 <{hierarchical_name = "top.out65", lifetime = 1 : i32, name = "out65", node_id = 25 : i64, semantic_type = !w65}> {}
        talos.sv.symbol.variable @out129 <{hierarchical_name = "top.out129", lifetime = 1 : i32, name = "out129", node_id = 26 : i64, semantic_type = !w129}> {}
        talos.sv.symbol.variable @outq <{hierarchical_name = "top.outq", lifetime = 1 : i32, name = "outq", node_id = 27 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @outs <{hierarchical_name = "top.outs", lifetime = 1 : i32, name = "outs", node_id = 28 : i64, semantic_type = !str}> {}
        talos.sv.symbol.variable @outbyte <{hierarchical_name = "top.outbyte", lifetime = 1 : i32, name = "outbyte", node_id = 29 : i64, semantic_type = !byte}> {}

        // Packed and unpacked arrays (<=64, >64, >128): literal X yields 0.
        // CHECK-LABEL: simulation.func private @unit_1(
        // CHECK: %c0_i32 = arith.constant 0 : i32
        // CHECK: %false = arith.constant false
        // CHECK: simulation.ref.store %false to %{{arg[0-9]+}} : i1
        // CHECK: simulation.ref.store %false to %{{arg[0-9]+}} : i1
        // CHECK: simulation.ref.store %false to %{{arg[0-9]+}} : i1
        // CHECK: simulation.ref.store %c0_i32 to %{{arg[0-9]+}} : i32
        // CHECK: simulation.aggregate.default : !simulation.packed_array<64 : 0 x i1>
        // CHECK: simulation.aggregate.default : !simulation.packed_array<128 : 0 x i1>
        // CHECK: %[[CALL:.*]] = simulation.call @unit_0(
        // CHECK: simulation.array.extract_dynamic %{{.+}}[%{{.+}}] : (!simulation.packed_array<3 : 0 x i1>, i65) -> i1
        talos.sv.symbol.procedural_block @arrays <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.p4", referenced_symbol = @r::@top::@body::@p4, semantic_type = !w4}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 37 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.p65", referenced_symbol = @r::@top::@body::@p65, semantic_type = !w65}> {}
                  talos.sv.expression.integer_literal <{constant_value = "65'b1", node_id = 43 : i64, semantic_type = !w65}> attributes {two_state_pattern = "65'hz"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.p129", referenced_symbol = @r::@top::@body::@p129, semantic_type = !w129}> {}
                  talos.sv.expression.integer_literal <{constant_value = "129'b1", node_id = 49 : i64, semantic_type = !w129}> attributes {two_state_pattern = "129'hz000000000000000001"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.u32", referenced_symbol = @r::@top::@body::@u32, semantic_type = !u32}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 55 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !w65}> {
                talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.out65", referenced_symbol = @r::@top::@body::@out65, semantic_type = !w65}> {}
                talos.sv.expression.element_select <{node_id = 59 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.u65", referenced_symbol = @r::@top::@body::@u65, semantic_type = !u65}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 61 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bz"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 63 : i64, semantic_type = !w129}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.out129", referenced_symbol = @r::@top::@body::@out129, semantic_type = !w129}> {}
                talos.sv.expression.element_select <{node_id = 65 : i64, semantic_type = !w129}> {
                  talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.u129", referenced_symbol = @r::@top::@body::@u129, semantic_type = !u129}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 67 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
                }
              }
            }
            // Call index with elaborated_constant runs in 2-state and is valid.
            talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 69 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 71 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.p4", referenced_symbol = @r::@top::@body::@p4, semantic_type = !w4}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 73 : i64, referenced_path = "top.ix", referenced_symbol = @r::@top::@body::@ix, semantic_type = !w4, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "4'b0x01"} {}
                }
              }
            }
          }
        }

        // Dynamic array, queue (brackets, slices, delete, insert), string
        // (brackets, getc, putc, substr): literal X/Z lowers to -1 or empty.
        // CHECK-LABEL: simulation.func private @unit_2(
        // CHECK: simulation.container.read %{{.+}}, %c-1_i64
        // CHECK: simulation.container.create %c0_i64 {{.*}}-> !simulation.queue<i32, 0>
        // CHECK: simulation.container.create %c0_i64 {{.*}}-> !simulation.queue<i32, 0>
        // CHECK: simulation.queue.delete %{{.+}}[%c-1_i64
        // CHECK: simulation.queue.insert %{{.+}} into %{{.+}}[%c-1_i64
        // CHECK: simulation.string.getc %{{.+}}, %c-1_i64
        // CHECK: simulation.string.putc %{{.+}}, %c-1_i64
        // CHECK: simulation.string.getc %{{.+}}, %c-1_i64
        // CHECK: simulation.string.putc %{{.+}}, %c-1_i64
        // CHECK: simulation.string.substr %{{.+}}, %c-1_i64{{[^,]*}}, %c1_i64
        // CHECK: simulation.string.substr %{{.+}}, %c0_i64{{[^,]*}}, %c-1_i64
        talos.sv.symbol.procedural_block @containers <{hierarchical_name = "top", node_id = 80 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 81 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 82 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 83 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 85 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.d", referenced_symbol = @r::@top::@body::@d, semantic_type = !dyn}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 87 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 88 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 89 : i64, semantic_type = !queue}> {
                talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "top.outq", referenced_symbol = @r::@top::@body::@outq, semantic_type = !queue}> {}
                talos.sv.expression.range_select <{node_id = 91 : i64, selection_kind = 0 : i32, semantic_type = !queue}> {
                  talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 93 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 94 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 95 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 96 : i64, semantic_type = !queue}> {
                talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.outq", referenced_symbol = @r::@top::@body::@outq, semantic_type = !queue}> {}
                talos.sv.expression.range_select <{node_id = 98 : i64, selection_kind = 0 : i32, semantic_type = !queue}> {
                  talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 100 : i64, semantic_type = !int}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 101 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bz"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 102 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 103 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                talos.sv.expression.conversion <{node_id = 105 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 106 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 107 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "insert", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 108 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                talos.sv.expression.conversion <{node_id = 110 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 111 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0z01"} {}
                }
                talos.sv.expression.integer_literal <{constant_value = "9", node_id = 112 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 113 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 114 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.outbyte", referenced_symbol = @r::@top::@body::@outbyte, semantic_type = !byte}> {}
                talos.sv.expression.element_select <{node_id = 116 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 118 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 119 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 120 : i64, semantic_type = !byte}> {
                talos.sv.expression.element_select <{node_id = 121 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 123 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                }
                talos.sv.expression.integer_literal <{constant_value = "65", node_id = 124 : i64, semantic_type = !byte}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 125 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 126 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "top.outbyte", referenced_symbol = @r::@top::@body::@outbyte, semantic_type = !byte}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "getc", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 128 : i64, semantic_type = !byte, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.conversion <{node_id = 130 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 131 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0z01"} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 132 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "putc", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 133 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                talos.sv.expression.conversion <{node_id = 135 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 136 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                }
                talos.sv.expression.integer_literal <{constant_value = "66", node_id = 137 : i64, semantic_type = !byte}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 138 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 139 : i64, semantic_type = !str}> {
                talos.sv.expression.named_value <{node_id = 140 : i64, referenced_path = "top.outs", referenced_symbol = @r::@top::@body::@outs, semantic_type = !str}> {}
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "substr", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 141 : i64, semantic_type = !str, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 142 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.conversion <{node_id = 143 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 144 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 145 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 146 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 147 : i64, semantic_type = !str}> {
                talos.sv.expression.named_value <{node_id = 148 : i64, referenced_path = "top.outs", referenced_symbol = @r::@top::@body::@outs, semantic_type = !str}> {}
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "substr", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 149 : i64, semantic_type = !str, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 150 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 151 : i64, semantic_type = !int}> {}
                  talos.sv.expression.conversion <{node_id = 152 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 153 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0z01"} {}
                  }
                }
              }
            }
          }
        }

        // Associative arrays (int, >64 packed struct, >128 packed union,
        // wildcard): literal X/Z passes a 4-state logic key; call passes 2-state.
        // CHECK-LABEL: simulation.func private @unit_3(
        // CHECK: simulation.assoc.read {{.*}}!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>
        // CHECK: simulation.assoc.exists {{.*}}!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>
        // CHECK: simulation.assoc.delete {{.*}}!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>
        // CHECK: simulation.assoc.read {{.*}}!simulation.assoc_array<i65, i32, false, false>, !simulation.logic<65>
        // CHECK: simulation.assoc.read {{.*}}!simulation.assoc_array<i129, i32, false, false>, !simulation.logic<129>
        // CHECK: simulation.logic.constant false, true {{.*}}: !simulation.logic<1>
        // CHECK: simulation.box.pack %{{.+}} : (!simulation.dynamic_array<!simulation.logic<1>>) -> !simulation.box
        // CHECK: simulation.assoc.exists {{.*}}!simulation.assoc_array<!simulation.box, i32, false, true>, !simulation.box
        // CHECK: simulation.call @unit_0(
        // CHECK: simulation.box.pack %{{.+}} : (!simulation.dynamic_array<i32>) -> !simulation.box
        // CHECK: simulation.assoc.exists {{.*}}!simulation.assoc_array<!simulation.box, i32, false, true>, !simulation.box
        talos.sv.symbol.procedural_block @assocs <{hierarchical_name = "top", node_id = 160 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 161 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 162 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 163 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 165 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 166 : i64, referenced_path = "top.ai", referenced_symbol = @r::@top::@body::@ai, semantic_type = !aint}> {}
                  talos.sv.expression.conversion <{node_id = 167 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 168 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 169 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 170 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 171 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 172 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 173 : i64, referenced_path = "top.ai", referenced_symbol = @r::@top::@body::@ai, semantic_type = !aint}> {}
                  talos.sv.expression.conversion <{node_id = 174 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 175 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 176 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 177 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 178 : i64, referenced_path = "top.ai", referenced_symbol = @r::@top::@body::@ai, semantic_type = !aint}> {}
                talos.sv.expression.conversion <{node_id = 179 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 180 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0z01"} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 181 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 182 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 183 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 184 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 185 : i64, referenced_path = "top.as", referenced_symbol = @r::@top::@body::@as, semantic_type = !astruct}> {}
                  talos.sv.expression.conversion <{node_id = 186 : i64, semantic_type = !pstruct}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "129'b1", node_id = 187 : i64, semantic_type = !w129}> attributes {two_state_pattern = "129'hz000000000000000001"} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 188 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 189 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 190 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 191 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 192 : i64, referenced_path = "top.au", referenced_symbol = @r::@top::@body::@au, semantic_type = !aunion}> {}
                  talos.sv.expression.conversion <{node_id = 193 : i64, semantic_type = !punion}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "129'b1", node_id = 194 : i64, semantic_type = !w129}> attributes {two_state_pattern = "129'hz000000000000000001"} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 195 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 196 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 197 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 198 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 199 : i64, referenced_path = "top.aw", referenced_symbol = @r::@top::@body::@aw, semantic_type = !awild}> {}
                  talos.sv.expression.conversion <{node_id = 200 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 201 : i64, semantic_type = !w4}> attributes {two_state_pattern = "4'b0x01"} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 202 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 203 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 204 : i64, referenced_path = "top.outi", referenced_symbol = @r::@top::@body::@outi, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 205 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 206 : i64, referenced_path = "top.aw", referenced_symbol = @r::@top::@body::@aw, semantic_type = !awild}> {}
                  talos.sv.expression.conversion <{node_id = 207 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 208 : i64, referenced_path = "top.ix", referenced_symbol = @r::@top::@body::@ix, semantic_type = !w4, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "4'b0x01"} {}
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
