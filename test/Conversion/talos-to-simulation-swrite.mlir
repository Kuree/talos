// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.swrite_test <{definition_kind = 0 : i32, hierarchical_name = "swrite_test", name = "swrite_test", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.swrite_test <{hierarchical_name = "swrite_test", is_uninstantiated = false, name = "swrite_test", node_id = 3 : i64, referenced_path = "swrite_test", referenced_symbol = @s0.swrite_test}> {
      talos.sv.symbol.instance_body @s4.swrite_test <{hierarchical_name = "swrite_test", name = "swrite_test", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.text <{hierarchical_name = "swrite_test.text", lifetime = 1 : i32, name = "text", node_id = 5 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.variable @s6.bits <{hierarchical_name = "swrite_test.bits", lifetime = 1 : i32, name = "bits", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.bytes <{hierarchical_name = "swrite_test.bytes", lifetime = 1 : i32, name = "bytes", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.integral<8, true, false, 7 : 0, byte>>}> {
        }
        talos.sv.symbol.variable @s8.value <{hierarchical_name = "swrite_test.value", lifetime = 1 : i32, name = "value", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "swrite_test", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
                talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$swrite", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.swrite_test", system_scope_path = "swrite_test", system_scope_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "swrite_test.text", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 16 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.string_literal <{constant_value = "%m value=%0d", node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<95 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "swrite_test.value", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s8.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
                talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$swriteh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 20 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.swrite_test", system_scope_path = "swrite_test", system_scope_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "swrite_test.bits", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s6.bits, semantic_type = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 23 : i64, semantic_type = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "swrite_test.value", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s8.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.empty_argument <{node_id = 25 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "swrite_test.text", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
                talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$swrite", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 28 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.swrite_test", system_scope_path = "swrite_test", system_scope_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "swrite_test.bytes", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s7.bytes, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 31 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.string_literal <{constant_value = "%0s", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "swrite_test.bits", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s6.bits, semantic_type = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$swrite", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 35 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.swrite_test", system_scope_path = "swrite_test", system_scope_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "swrite_test.text", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 38 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.string_literal <{constant_value = "%s", node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "swrite_test.bytes", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s7.bytes, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.integral<8, true, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
                talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$sformat", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 42 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.swrite_test", system_scope_path = "swrite_test", system_scope_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "swrite_test.text", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 45 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "swrite_test.text", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "swrite_test.value", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s8.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.string_literal <{constant_value = "", node_id = 48 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
                talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$sformat", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 50 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.swrite_test", system_scope_path = "swrite_test", system_scope_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "swrite_test.text", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.empty_argument <{node_id = 53 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.string_literal <{constant_value = "%d", node_id = 54 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "swrite_test.value", referenced_symbol = @s1.$root::@s3.swrite_test::@s4.swrite_test::@s8.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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

// CHECK-DAG: %[[EMPTY_LITERAL:.*]] = arith.constant 0 : i8
// CHECK: %[[DECIMAL:.*]] = simulation.string.output_format {{.*}} radix = <decimal> flags = [0, 1] <{library_cell = "work.swrite_test", scope = "swrite_test"
// CHECK-NEXT: simulation.ref.store %[[DECIMAL]]
// CHECK: %[[HEX:.*]] = simulation.string.output_format {{.*}} radix = <hex> flags = [1, 2, 8] <{library_cell = "work.swrite_test", scope = "swrite_test"
// CHECK-NEXT: %[[PACKED:.*]] = simulation.string.to_packed %[[HEX]] : (!simulation.string) -> i128
// CHECK: %[[BYTES:.*]] = simulation.string.output_format {{.*}} radix = <decimal> flags = [0, 0] <{library_cell = "work.swrite_test", scope = "swrite_test"
// CHECK: %[[BYTE0:.*]] = simulation.string.getc %[[BYTES]], {{.*}} : (!simulation.string, i64) -> i8
// CHECK: simulation.aggregate.construct %[[BYTE0]], {{.*}} -> !simulation.unpacked_array<0 : 15 x i8, #simulation.storage_layout<size = 16, alignment = 1, stride = 1, offsets = []>>
// CHECK: %[[ARRAY_REF0:.*]] = simulation.ref.subelement {{.*}}{{\[\[0\]\]}}
// CHECK-NEXT: %[[ARRAY_BYTE0:.*]] = simulation.ref.load %[[ARRAY_REF0]] : !simulation.ref<i8> -> i8
// CHECK: %[[ARRAY_LOGIC0:.*]] = simulation.logic.from_bits %[[ARRAY_BYTE0]] : i8 -> !simulation.logic<8>
// CHECK: %[[ARRAY_PACKED:.*]] = simulation.logic.concat %[[ARRAY_LOGIC0]], {{.*}} -> !simulation.logic<128>
// CHECK: %[[ARRAY_STRING:.*]] = simulation.string.from_packed %[[ARRAY_PACKED]] : (!simulation.logic<128>) -> !simulation.string
// CHECK: simulation.string.output_format {{.*}}(%{{.*}}, %[[ARRAY_STRING]]) radix = <decimal> flags = [0, 8]
// CHECK: %[[DYNAMIC_FORMAT:.*]] = simulation.ref.load {{.*}} : !simulation.ref<!simulation.string> -> !simulation.string
// A non-format string literal remains its packed value. In particular, the
// empty literal is one null byte, so %s renders one space while %0s trims it.
// The text that %p prints for it follows, as the format is known only when it
// runs.
// CHECK: %[[SFORMAT:.*]] = simulation.string.output_format {{.*}}(%[[DYNAMIC_FORMAT]], %{{.*}}, %[[EMPTY_LITERAL]], %{{.*}}) radix = <decimal> flags = [40, 1, 1024] <{library_cell = "work.swrite_test", scope = "swrite_test"
// CHECK-NEXT: simulation.ref.store %[[SFORMAT]]
// CHECK: %[[LITERAL_SFORMAT:.*]] = simulation.string.output_format {{.*}}(%{{.*}}, %{{.*}}) radix = <decimal> flags = [32, 1] <{library_cell = "work.swrite_test", scope = "swrite_test"
// CHECK-NEXT: simulation.ref.store %[[LITERAL_SFORMAT]]
