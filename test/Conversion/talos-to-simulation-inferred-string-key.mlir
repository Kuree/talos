// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Constant string keys formed from packed/string concatenations and
// replications resolve to element watches; uncertain keys (X/Z or dynamic)
// wait on the whole associative array (IEEE 1800-2023 6.16, 11.4.12).

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!b2 = !talos.ranged_packed_array<1 : 0 x !bit>
!b4 = !talos.ranged_packed_array<3 : 0 x !bit>
!l4 = !talos.ranged_packed_array<3 : 0 x !logic>
!b8 = !talos.ranged_packed_array<7 : 0 x !bit>
!l8 = !talos.ranged_packed_array<7 : 0 x !logic>
!b12 = !talos.ranged_packed_array<11 : 0 x !bit>
!b16 = !talos.ranged_packed_array<15 : 0 x !bit>
!w130 = !talos.ranged_packed_array<129 : 0 x !logic>
!ps = !talos.source_aggregate<"t", true, false, false, false, true, false, 72, 72, 72, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 2 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<69 : 0 x !logic>}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !b2}]>
!us = !talos.source_aggregate<"t", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!mi = !talos.assoc<!talos.string, !int, false>
!mw = !talos.assoc<!talos.string, !w130, false>
!mp = !talos.assoc<!talos.string, !ps, false>
!mu = !talos.assoc<!talos.string, !us, false>

// NAMES: always_comb {t.mi["A"], t.mi["AB"], t.mi["ZZZ"], t.mp["B"], t.mw["U"]}
// NAMES-NEXT: always_comb {t.mu["AB"]}
// NAMES-NEXT: always_comb {t.mi}
// NAMES-NEXT: always_comb {t.mi, t.nib}

// Constant keys watch only resolved elements ('A'=65, 'AB'=16961, 'ZZZ'=5921370, 'U'=85, 'B'=66).
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: simulation.managed.watch element %{{.+}} element [1, 0, 32, 65, 2, 0, 32, 16961, 3, 0, 32, 5921370]
// CHECK-DAG: simulation.managed.watch element %{{.+}} element [1, 0, 130, 85]
// CHECK-DAG: simulation.managed.watch element %{{.+}} element [1, 0, 72, 66]
// Unpacked struct element uses observer watch.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.suspend.observe
// Uncertain keys (X/Z bit or dynamic nibble) fall back to whole-array watches.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: managed.watch element
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any %arg1,
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: managed.watch element
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any %arg1, %arg2,

talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 2 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.variable @mi <{hierarchical_name = "t.mi", lifetime = 1 : i32, name = "mi", node_id = 10 : i64, semantic_type = !mi}> {}
      talos.sv.symbol.variable @mw <{hierarchical_name = "t.mw", lifetime = 1 : i32, name = "mw", node_id = 11 : i64, semantic_type = !mw}> {}
      talos.sv.symbol.variable @mp <{hierarchical_name = "t.mp", lifetime = 1 : i32, name = "mp", node_id = 12 : i64, semantic_type = !mp}> {}
      talos.sv.symbol.variable @mu <{hierarchical_name = "t.mu", lifetime = 1 : i32, name = "mu", node_id = 13 : i64, semantic_type = !mu}> {}
      talos.sv.symbol.variable @nib <{hierarchical_name = "t.nib", lifetime = 1 : i32, name = "nib", node_id = 14 : i64, semantic_type = !b4}> {}
      talos.sv.symbol.variable @oi <{hierarchical_name = "t.oi", lifetime = 1 : i32, name = "oi", node_id = 15 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @ow <{hierarchical_name = "t.ow", lifetime = 1 : i32, name = "ow", node_id = 16 : i64, semantic_type = !w130}> {}
      talos.sv.symbol.variable @op <{hierarchical_name = "t.op", lifetime = 1 : i32, name = "op", node_id = 17 : i64, semantic_type = !ps}> {}
      talos.sv.symbol.variable @ou <{hierarchical_name = "t.ou", lifetime = 1 : i32, name = "ou", node_id = 18 : i64, semantic_type = !us}> {}

      // unit_0: packed concat ("A"), packed repl ("U"), 12-bit leading-zero
      // concat ("B"), string+packed concat ("AB"), string repl ("ZZZ").
      talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 20 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.list <{node_id = 21 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "t.oi", referenced_symbol = @r::@t::@b::@oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 25 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.mi", referenced_symbol = @r::@t::@b::@mi, semantic_type = !mi}> {}
                talos.sv.expression.conversion <{node_id = 27 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 28 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 29 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h1", node_id = 30 : i64, semantic_type = !b4}> {}
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !w130}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "t.ow", referenced_symbol = @r::@t::@b::@ow, semantic_type = !w130}> {}
              talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !w130}> {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "t.mw", referenced_symbol = @r::@t::@b::@mw, semantic_type = !mw}> {}
                talos.sv.expression.conversion <{node_id = 36 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.replication <{node_id = 37 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4", node_id = 38 : i64, semantic_type = !int}> {}
                    talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 39 : i64, semantic_type = !b2}> {}
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !ps}> {
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.op", referenced_symbol = @r::@t::@b::@op, semantic_type = !ps}> {}
              talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !ps}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.mp", referenced_symbol = @r::@t::@b::@mp, semantic_type = !mp}> {}
                talos.sv.expression.conversion <{node_id = 45 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 46 : i64, semantic_type = !b12}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h0", node_id = 47 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 48 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h2", node_id = 49 : i64, semantic_type = !b4}> {}
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "t.oi", referenced_symbol = @r::@t::@b::@oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "t.mi", referenced_symbol = @r::@t::@b::@mi, semantic_type = !mi}> {}
                talos.sv.expression.concatenation <{node_id = 55 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.conversion <{node_id = 56 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.string_literal <{constant_value = "A", node_id = 57 : i64, semantic_type = !b8}> {}
                  }
                  talos.sv.expression.concatenation <{node_id = 58 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 59 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h2", node_id = 60 : i64, semantic_type = !b4}> {}
                  }
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "t.oi", referenced_symbol = @r::@t::@b::@oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 64 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "t.mi", referenced_symbol = @r::@t::@b::@mi, semantic_type = !mi}> {}
                talos.sv.expression.replication <{node_id = 66 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", node_id = 67 : i64, semantic_type = !int}> {}
                  talos.sv.expression.conversion <{node_id = 68 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.string_literal <{constant_value = "Z", node_id = 69 : i64, semantic_type = !b8}> {}
                  }
                }
              }
            }
          }
        }
      }

      // unit_1: ou = mu[{"A", "B"}];
      talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "t", node_id = 70 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !us}> {
            talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "t.ou", referenced_symbol = @r::@t::@b::@ou, semantic_type = !us}> {}
            talos.sv.expression.element_select <{node_id = 74 : i64, semantic_type = !us}> {
              talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "t.mu", referenced_symbol = @r::@t::@b::@mu, semantic_type = !mu}> {}
              talos.sv.expression.conversion <{node_id = 76 : i64, semantic_type = !talos.string}> {
                talos.sv.expression.concatenation <{node_id = 77 : i64, semantic_type = !b16}> {
                  talos.sv.expression.string_literal <{constant_value = "A", node_id = 78 : i64, semantic_type = !b8}> {}
                  talos.sv.expression.string_literal <{constant_value = "B", node_id = 79 : i64, semantic_type = !b8}> {}
                }
              }
            }
          }
        }
      }

      // unit_2: oi = mi[string'({4'h4, 4'b000x})];
      talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "t", node_id = 80 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "t.oi", referenced_symbol = @r::@t::@b::@oi, semantic_type = !int}> {}
            talos.sv.expression.element_select <{node_id = 84 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "t.mi", referenced_symbol = @r::@t::@b::@mi, semantic_type = !mi}> {}
              talos.sv.expression.conversion <{node_id = 86 : i64, semantic_type = !talos.string}> {
                talos.sv.expression.concatenation <{node_id = 87 : i64, semantic_type = !l8}> {
                  talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 88 : i64, semantic_type = !b4}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4'b000x", node_id = 89 : i64, semantic_type = !l4}> {}
                }
              }
            }
          }
        }
      }

      // unit_3: oi = mi[string'({4'h4, nib})];
      talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "t", node_id = 90 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "t.oi", referenced_symbol = @r::@t::@b::@oi, semantic_type = !int}> {}
            talos.sv.expression.element_select <{node_id = 94 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "t.mi", referenced_symbol = @r::@t::@b::@mi, semantic_type = !mi}> {}
              talos.sv.expression.conversion <{node_id = 96 : i64, semantic_type = !talos.string}> {
                talos.sv.expression.concatenation <{node_id = 97 : i64, semantic_type = !b8}> {
                  talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 98 : i64, semantic_type = !b4}> {}
                  talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "t.nib", referenced_symbol = @r::@t::@b::@nib, semantic_type = !b4}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
