// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A bit of a random two-state vector at a constant index that is out of range
// reads as 0 (IEEE 1800-2023 11.5.1) and is no evaluation error: the only
// condition of the constraint is that x, bit 4 of the candidate, is 0.
//
//   module top;
//     parameter int P = 4;
//     bit [3:0] v; int ok; bit x;
//     initial ok = std::randomize(v, x) with { x == v[P]; };
//   endmodule

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.parameter @s5.P <{constant_value = "4", hierarchical_name = "top.P", name = "P", node_id = 5 : i64, semantic_type = !t0}> {
          talos.sv.expression.integer_literal <{constant_value = "4", node_id = 6 : i64, semantic_type = !t0}> {}
          talos.sv.source.value_default <{node_id = 7 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "4", node_id = 9 : i64, semantic_type = !t0}> {}
          }
        }
        talos.sv.symbol.variable @s6.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !t1>}> {}
        talos.sv.symbol.variable @s7.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 11 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s8.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 12 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !t0}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.ok, semantic_type = !t0}> {}
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> {
                talos.sv.constraint.list <{item_count = 1 : i64, node_id = 18 : i64}> {
                  talos.sv.constraint.expression <{is_soft = false, node_id = 19 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 20 : i64, operator_kind = 9 : i32, semantic_type = !t1}> {
                      talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.x, semantic_type = !t1}> {}
                      talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !t1}> {
                        talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.v, semantic_type = !talos.ranged_packed_array<3 : 0 x !t1>}> {}
                        talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.P", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.P, semantic_type = !t0}> {}
                      }
                    }
                  }
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !t1>}> {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.v, semantic_type = !talos.ranged_packed_array<3 : 0 x !t1>}> {}
                  talos.sv.expression.empty_argument <{node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !t1>}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !t1}> {
                  talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.x, semantic_type = !t1}> {}
                  talos.sv.expression.empty_argument <{node_id = 30 : i64, semantic_type = !t1}> {}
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
// CHECK: ^bb1([[RANDOM:%.+]]: i64, {{%.+}}: i64):
// CHECK: [[MASK:%.+]] = arith.constant {simulation.rematerialized} 15 : i64
// CHECK-NEXT: [[REST:%.+]] = arith.andi [[RANDOM]], [[MASK]] : i64
// CHECK: [[SHIFTED:%.+]] = arith.shrui [[REST]], {{%.+}} : i64
// CHECK-NEXT: [[X:%.+]] = arith.trunci [[SHIFTED]] : i64 to i1
// CHECK: [[HOLDS:%.+]] = arith.xori [[X]], {{%.+}} : i1
// CHECK-NEXT: cf.cond_br [[HOLDS]], ^bb4([[REST]] : i64), ^bb2
// CHECK: ^bb4([[SOLUTION:%.+]]: i64):
// CHECK: [[BITS:%.+]] = arith.shrui [[SOLUTION]], {{%.+}} : i64
// CHECK-NEXT: [[VALUE:%.+]] = arith.trunci [[BITS]] : i64 to i1
// CHECK: simulation.ref.store [[VALUE]] to %arg3 : i1
