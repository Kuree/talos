// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Bits of a select outside of its value read as x (IEEE 1800-2023 11.5.1), so a
// condition that names some is evaluated when the event happens (9.4.2.3) and
// not taken from storage. A select inside of its value keeps the direct wait.
//
//   always @(negedge c iff p[0-:2]) n++;
//   always @(negedge c iff p[1-:2]) n++;
//   initial begin wait (w[0-:2]); n++; end    // w is a net

// CHECK-NOT: talos.sv.
// CHECK: simulation.suspend.observe
// CHECK-SAME: conditions 1 edges [2] indices [0]
// CHECK: simulation.ref.extract %{{.*}} from 0
// CHECK: simulation.suspend.edge_iff negedge
// CHECK: simulation.suspend.change %{{.*}} : !simulation.net<

module {
  talos.sv.symbol.definition @s0.outside_select <{definition_kind = 0 : i32, hierarchical_name = "outside_select", name = "outside_select", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.outside_select <{hierarchical_name = "outside_select", is_uninstantiated = false, name = "outside_select", node_id = 3 : i64, referenced_path = "outside_select", referenced_symbol = @s0.outside_select}> {
      talos.sv.symbol.instance_body @s4.outside_select <{hierarchical_name = "outside_select", name = "outside_select", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.c <{hierarchical_name = "outside_select.c", lifetime = 1 : i32, name = "c", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.p <{hierarchical_name = "outside_select.p", lifetime = 1 : i32, name = "p", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.net @s7.w <{hierarchical_name = "outside_select.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s8.n <{hierarchical_name = "outside_select.n", lifetime = 1 : i32, name = "n", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "outside_select", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 10 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = true, node_id = 11 : i64}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "outside_select.c", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s5.c, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              }
              talos.sv.expression.range_select <{node_id = 13 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<0 : -1 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "outside_select.p", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s6.p, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
              talos.sv.expression.unary_op <{node_id = 18 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "outside_select.n", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s8.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "outside_select", node_id = 20 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 21 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = true, node_id = 22 : i64}> {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "outside_select.c", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s5.c, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              }
              talos.sv.expression.range_select <{node_id = 24 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "outside_select.p", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s6.p, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
              talos.sv.expression.unary_op <{node_id = 29 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "outside_select.n", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s8.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "outside_select", node_id = 31 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 32 : i64}> {
            talos.sv.statement.list <{node_id = 33 : i64}> {
              talos.sv.statement.wait <{node_id = 34 : i64}> {
                talos.sv.expression.range_select <{node_id = 35 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<0 : -1 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "outside_select.w", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s7.w, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "2", node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                }
                talos.sv.statement.empty <{node_id = 39 : i64}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
                talos.sv.expression.unary_op <{node_id = 41 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "outside_select.n", referenced_symbol = @s1.$root::@s3.outside_select::@s4.outside_select::@s8.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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

