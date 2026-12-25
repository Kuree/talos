// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A part-select at a random index that is partly out of the bounds of a two-state
// vector keeps the bits that exist, and the others are 0 (IEEE 1800-2023 11.5.1).
// Bit 0 of the vector is bit 1 of v[0 -: 2], and bit 4 is bit 0 of v[5 -: 2].
//
//   module top;
//     bit [4:0] v; int n; int ok;
//     initial ok = std::randomize(v, n) with { v[n -: 2] == 2; };
//   endmodule

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.ranged_packed_array<4 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t2 = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.variable @s6.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 6 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s7.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 7 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !t0}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.ok, semantic_type = !t0}> {}
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 13 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 14 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                      talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !t2}> {
                        talos.sv.expression.range_select <{node_id = 17 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<4 : 3 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                          talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !t1}> {}
                          talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.n, semantic_type = !t0}> {}
                          talos.sv.expression.integer_literal <{constant_value = "2", node_id = 20 : i64, semantic_type = !t0}> {}
                        }
                      }
                      talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !t2}> attributes {folded_constant = "32'd2", zero_extends} {
                        talos.sv.expression.integer_literal <{constant_value = "2", node_id = 22 : i64, semantic_type = !t0}> {}
                      }
                    }
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !t1}> {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !t1}> {}
                  talos.sv.expression.empty_argument <{node_id = 25 : i64, semantic_type = !t1}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !t0}> {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.n, semantic_type = !t0}> {}
                  talos.sv.expression.empty_argument <{node_id = 28 : i64, semantic_type = !t0}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: [[V:%.+]] = arith.trunci {{%.+}} : i64 to i5
// CHECK: arith.cmpi sle, [[N:%.+]], %c5_i64{{.*}} : i64
// CHECK: [[ONE:%.+]] = arith.constant {{.*}} 1 : i64
// CHECK-NEXT: [[ISZERO:%.+]] = arith.cmpi slt, [[N]], [[ONE]] : i64
// CHECK-NEXT: [[WIDE:%.+]] = arith.extui [[V]] : i5 to i67
// CHECK-NEXT: [[PAD:%.+]] = arith.constant {{.*}} 1 : i67
// CHECK-NEXT: [[PADDED:%.+]] = arith.shli [[WIDE]], [[PAD]] : i67
// CHECK-NEXT: [[BELOW:%.+]] = arith.trunci [[PADDED]] : i67 to i2
// CHECK: arith.select [[ISZERO]], [[BELOW]], {{%.+}} : i2
// CHECK: [[TOP:%.+]] = arith.constant {{.*}} 5 : i67
// CHECK-NEXT: [[SHIFTED:%.+]] = arith.shrui {{%.+}}, [[TOP]] : i67
// CHECK-NEXT: [[ABOVE:%.+]] = arith.trunci [[SHIFTED]] : i67 to i2
// CHECK-NEXT: arith.select {{%.+}}, {{%.+}}, [[ABOVE]] : i2
