// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.13: the inside operator uses the equality operator on
// nonintegral expressions, and 11.3.1 gives that operator real operands. A
// real selector therefore matches its set with floating-point comparisons --
// both the singleton values and the endpoints of a range.

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: arith.cmpf oeq, %{{.*}}, %{{.*}} : f64
// CHECK: arith.cmpf oge, %{{.*}}, %{{.*}} : f64
// CHECK: arith.cmpf ole, %{{.*}}, %{{.*}} : f64

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.d <{hierarchical_name = "t.d", lifetime = 1 : i32, name = "d", node_id = 5 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.variable @s6.hits <{hierarchical_name = "t.hits", lifetime = 1 : i32, name = "hits", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "t", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 8 : i64}> {
            talos.sv.expression.inside <{item_count = 2 : i64, node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.d", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.d, semantic_type = !talos.real}> attributes {is_signed = false} {
              }
              talos.sv.expression.real_literal <{constant_value = "2.5", node_id = 11 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
              }
              talos.sv.expression.value_range <{node_id = 12 : i64, range_kind = 0 : i32, semantic_type = !talos.void}> attributes {is_signed = false} {
                talos.sv.expression.real_literal <{constant_value = "1", node_id = 13 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
                }
                talos.sv.expression.real_literal <{constant_value = "3", node_id = 14 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.hits", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.hits, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}

