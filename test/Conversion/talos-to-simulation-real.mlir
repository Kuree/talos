// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.real_aggregate <{definition_kind = 0 : i32, hierarchical_name = "real_aggregate", name = "real_aggregate", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.real_arithmetic <{definition_kind = 0 : i32, hierarchical_name = "real_arithmetic", name = "real_arithmetic", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.real_literal <{definition_kind = 0 : i32, hierarchical_name = "real_literal", name = "real_literal", node_id = 2 : i64}> {
  }
  talos.sv.symbol.definition @s3.real_port <{definition_kind = 0 : i32, hierarchical_name = "real_port", name = "real_port", node_id = 3 : i64}> {
  }
  talos.sv.symbol.definition @s4.shortreal_value <{definition_kind = 0 : i32, hierarchical_name = "shortreal_value", name = "shortreal_value", node_id = 4 : i64}> {
  }
  talos.sv.symbol.root @s5.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 5 : i64}> {
    talos.sv.symbol.compilation_unit @s6 <{hierarchical_name = "$unit", node_id = 6 : i64}> {
    }
    talos.sv.symbol.instance @s7.real_aggregate <{hierarchical_name = "real_aggregate", is_uninstantiated = false, name = "real_aggregate", node_id = 7 : i64, referenced_path = "real_aggregate", referenced_symbol = @s0.real_aggregate}> {
      talos.sv.symbol.instance_body @s8.real_aggregate <{hierarchical_name = "real_aggregate", name = "real_aggregate", node_id = 8 : i64}> {
        talos.sv.symbol.variable @s9.values <{hierarchical_name = "real_aggregate.values", lifetime = 1 : i32, name = "values", node_id = 9 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.real>}> {
        }
      }
    }
    talos.sv.symbol.instance @s10.real_arithmetic <{hierarchical_name = "real_arithmetic", is_uninstantiated = false, name = "real_arithmetic", node_id = 10 : i64, referenced_path = "real_arithmetic", referenced_symbol = @s1.real_arithmetic}> {
      talos.sv.symbol.instance_body @s11.real_arithmetic <{hierarchical_name = "real_arithmetic", name = "real_arithmetic", node_id = 11 : i64}> {
        talos.sv.symbol.variable @s12.lhs <{hierarchical_name = "real_arithmetic.lhs", lifetime = 1 : i32, name = "lhs", node_id = 12 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.variable @s13.rhs <{hierarchical_name = "real_arithmetic.rhs", lifetime = 1 : i32, name = "rhs", node_id = 13 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "real_arithmetic", node_id = 14 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.real}> {
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "real_arithmetic.lhs", referenced_symbol = @s5.$root::@s10.real_arithmetic::@s11.real_arithmetic::@s12.lhs, semantic_type = !talos.real}> {
              }
              talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 0 : i32, semantic_type = !talos.real}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "real_arithmetic.lhs", referenced_symbol = @s5.$root::@s10.real_arithmetic::@s11.real_arithmetic::@s12.lhs, semantic_type = !talos.real}> {
                }
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "real_arithmetic.rhs", referenced_symbol = @s5.$root::@s10.real_arithmetic::@s11.real_arithmetic::@s13.rhs, semantic_type = !talos.real}> {
                }
              }
            }
          }
        }
      }
    }
    talos.sv.symbol.instance @s15.real_literal <{hierarchical_name = "real_literal", is_uninstantiated = false, name = "real_literal", node_id = 21 : i64, referenced_path = "real_literal", referenced_symbol = @s2.real_literal}> {
      talos.sv.symbol.instance_body @s16.real_literal <{hierarchical_name = "real_literal", name = "real_literal", node_id = 22 : i64}> {
        talos.sv.symbol.variable @s17.value <{hierarchical_name = "real_literal.value", lifetime = 1 : i32, name = "value", node_id = 23 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.variable @s27.logic_target <{hierarchical_name = "real_literal.logic_target", lifetime = 1 : i32, name = "logic_target", node_id = 42 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "real_literal", node_id = 24 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !talos.real}> {
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "real_literal.value", referenced_symbol = @s5.$root::@s15.real_literal::@s16.real_literal::@s17.value, semantic_type = !talos.real}> {
              }
              talos.sv.expression.real_literal <{constant_value = "1.5", node_id = 28 : i64, semantic_type = !talos.real}> {
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "real_literal.logic_target", referenced_symbol = @s5.$root::@s15.real_literal::@s16.real_literal::@s27.logic_target, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              }
              talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "real_literal.value", referenced_symbol = @s5.$root::@s15.real_literal::@s16.real_literal::@s17.value, semantic_type = !talos.real}> {
              }
            }
          }
        }
      }
    }
    talos.sv.symbol.instance @s19.real_port <{hierarchical_name = "real_port", is_uninstantiated = false, name = "real_port", node_id = 29 : i64, referenced_path = "real_port", referenced_symbol = @s3.real_port}> {
      talos.sv.symbol.instance_body @s20.real_port <{hierarchical_name = "real_port", name = "real_port", node_id = 30 : i64}> {
        talos.sv.symbol.port @s21.value <{direction = 0 : i32, hierarchical_name = "real_port.value", name = "value", node_id = 31 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.variable @s22.value <{hierarchical_name = "real_port.value", lifetime = 1 : i32, name = "value", node_id = 32 : i64, semantic_type = !talos.real}> {
        }
      }
    }
    talos.sv.symbol.instance @s23.shortreal_value <{hierarchical_name = "shortreal_value", is_uninstantiated = false, name = "shortreal_value", node_id = 33 : i64, referenced_path = "shortreal_value", referenced_symbol = @s4.shortreal_value}> {
      talos.sv.symbol.instance_body @s24.shortreal_value <{hierarchical_name = "shortreal_value", name = "shortreal_value", node_id = 34 : i64}> {
        talos.sv.symbol.variable @s25.value <{hierarchical_name = "shortreal_value.value", lifetime = 1 : i32, name = "value", node_id = 35 : i64, semantic_type = !talos.shortreal}> {
        }
        talos.sv.symbol.procedural_block @s26 <{hierarchical_name = "shortreal_value", node_id = 36 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !talos.shortreal}> {
              talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "shortreal_value.value", referenced_symbol = @s5.$root::@s23.shortreal_value::@s24.shortreal_value::@s25.value, semantic_type = !talos.shortreal}> {
              }
              talos.sv.expression.conversion <{node_id = 40 : i64, semantic_type = !talos.shortreal}> {
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-DAG: arith.constant 1.500000e+00 : f64
// CHECK-DAG: arith.addf
// CHECK-DAG: simulation.storage.decl {{.*}} : f32
// CHECK-DAG: simulation.storage.decl {{.*}} : !simulation.unpacked_array<0 : 1 x f64>
// CHECK-DAG: simulation.storage.decl {{.*}} : f64
// A non-finite real converted to four-state integral data must become X.
// CHECK-DAG: %[[UNKNOWN_LOGIC:.*]] = simulation.logic.constant 0 : i8, -1 : i8 : !simulation.logic<8>
// CHECK: %[[REAL_VALUE:.*]] = simulation.ref.load {{.*}} : !simulation.ref<f64> -> f64
// CHECK: %[[REAL_BITS:.*]] = simulation.real.to_integer %[[REAL_VALUE]] signed = false : i8
// CHECK: %[[KNOWN_LOGIC:.*]] = simulation.logic.from_bits %[[REAL_BITS]] : i8 -> !simulation.logic<8>
// CHECK: %[[ENCODED:.*]] = arith.bitcast %[[REAL_VALUE]] : f64 to i64
// CHECK: %[[FINITE:.*]] = arith.cmpi ne, {{.*}} : i64
// CHECK: arith.select %[[FINITE]], %[[KNOWN_LOGIC]], %[[UNKNOWN_LOGIC]] : !simulation.logic<8>
// CHECK-NOT: talos.sv.
