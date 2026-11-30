// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.7: `a -> b` is logically equivalent to `!a || b`, and
// `a <-> b` to `(a -> b) && (b -> a)`.  Section 11.3.5 short-circuits `->`
// like `||`, so a left operand that is logically false skips the right one,
// while 11.4.7 evaluates each operand of `<->` exactly once.

module {
  talos.sv.symbol.definition @s0.t <{
    definition_kind = 0 : i32, hierarchical_name = "t", name = "t",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.t <{
      hierarchical_name = "t", is_uninstantiated = false, name = "t",
      node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t
    }> {
      talos.sv.symbol.instance_body @s4.t <{
        hierarchical_name = "t", name = "t", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.a <{
          hierarchical_name = "t.a", lifetime = 1 : i32, name = "a",
          node_id = 5 : i64,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {
        }
        talos.sv.symbol.variable @s6.b <{
          hierarchical_name = "t.b", lifetime = 1 : i32, name = "b",
          node_id = 6 : i64,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {
        }
        talos.sv.symbol.variable @s7.imp <{
          hierarchical_name = "t.imp", lifetime = 1 : i32, name = "imp",
          node_id = 7 : i64,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {
        }
        talos.sv.symbol.variable @s8.eqv <{
          hierarchical_name = "t.eqv", lifetime = 1 : i32, name = "eqv",
          node_id = 8 : i64,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {
        }
        talos.sv.symbol.procedural_block @s9 <{
          hierarchical_name = "t", node_id = 9 : i64, procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.expression_statement <{
                node_id = 12 : i64
              }> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 13 : i64,
                  semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 14 : i64,
                    referenced_path = "t.imp",
                    referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.imp,
                    semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.binary_op <{
                    node_id = 15 : i64,
                    operator_kind = 21 : i32,
                    semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 16 : i64,
                      referenced_path = "t.a",
                      referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.a,
                      semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                    }> attributes {
                      is_signed = false
                    } {
                    }
                    talos.sv.expression.named_value <{
                      node_id = 17 : i64,
                      referenced_path = "t.b",
                      referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.b,
                      semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                    }> attributes {
                      is_signed = false
                    } {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{
                node_id = 18 : i64
              }> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 19 : i64,
                  semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 20 : i64,
                    referenced_path = "t.eqv",
                    referenced_symbol = @s1.$root::@s3.t::@s4.t::@s8.eqv,
                    semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.binary_op <{
                    node_id = 21 : i64,
                    operator_kind = 22 : i32,
                    semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 22 : i64,
                      referenced_path = "t.a",
                      referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.a,
                      semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                    }> attributes {
                      is_signed = false
                    } {
                    }
                    talos.sv.expression.named_value <{
                      node_id = 23 : i64,
                      referenced_path = "t.b",
                      referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.b,
                      semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                    }> attributes {
                      is_signed = false
                    } {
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
}

// CHECK-LABEL: simulation.func private @unit_0
// `a -> b` negates the left operand and branches on the negation, so the
// right operand is only loaded on the path that needs it. Negating the truth
// value of a one-bit operand is the type-preserving ~a, which is true exactly
// when a is a known zero, so the branch tests a === 0 without four-state logic.
// CHECK: %[[ZERO:.*]] = simulation.logic.constant false, false
// CHECK: %[[A:.*]] = simulation.ref.load %arg1
// CHECK: %[[NOT_A:.*]] = simulation.logic.unary bit_not %[[A]]
// CHECK: %[[TAKEN:.*]] = simulation.logic.compare case_eq %[[A]], %[[ZERO]]
// CHECK: cf.cond_br %[[TAKEN]], ^bb2(%{{.*}} : !simulation.logic<1>), ^bb1
// CHECK: ^bb1:
// CHECK: %[[B:.*]] = simulation.logic.reduction or
// CHECK: %[[IMPLY:.*]] = simulation.logic.binary or %[[NOT_A]], %[[B]]
// CHECK: cf.br ^bb2(%[[IMPLY]] : !simulation.logic<1>)

// `a <-> b` evaluates both operands unconditionally and conjoins the two
// implications. One-bit logical connectives are the bitwise ones.
// CHECK: ^bb2(
// CHECK: %[[LA:.*]] = simulation.ref.load %arg1
// CHECK: %[[EA:.*]] = simulation.logic.reduction or %[[LA]]
// CHECK: %[[LB:.*]] = simulation.ref.load %arg2
// CHECK: %[[EB:.*]] = simulation.logic.reduction or %[[LB]]
// CHECK-DAG: %[[NOT_EB:.*]] = simulation.logic.unary bit_not %[[LB]]
// CHECK-DAG: %[[BACKWARD:.*]] = simulation.logic.binary or %[[NOT_EB]], %[[EA]]
// CHECK-DAG: %[[NOT_EA:.*]] = simulation.logic.unary bit_not %[[LA]]
// CHECK-DAG: %[[FORWARD:.*]] = simulation.logic.binary or %[[NOT_EA]], %[[EB]]
// CHECK: simulation.logic.binary and %[[FORWARD]], %[[BACKWARD]]
