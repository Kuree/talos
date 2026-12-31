// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Constant string keys formed from packed concatenations and replications
// compute the packed bits before byte extraction; uncertain keys wait on the
// whole associative array (IEEE 1800-2023 6.16, 11.4.12).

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
!pstruct = !talos.source_aggregate<"top", true, false, false, false, true, false, 72, 72, 72, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 2 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<69 : 0 x !logic>}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !b2}]>
!ustruct = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!mi = !talos.assoc<!talos.string, !int, false>
!mw = !talos.assoc<!talos.string, !w130, false>
!mp = !talos.assoc<!talos.string, !pstruct, false>
!mu = !talos.assoc<!talos.string, !ustruct, false>

// NAMES: always_comb {top.mi["A"]}
// NAMES-NEXT: always_comb {top.mw["U"]}
// NAMES-NEXT: always_comb {top.mp["B"]}
// NAMES-NEXT: always_comb {top.mu["AB"]}
// NAMES-NEXT: always_comb {top.mi["AB"]}
// NAMES-NEXT: always_comb {top.mi["ZZZ"]}
// NAMES-NEXT: always_comb {top.mi}
// NAMES-NEXT: always_comb {top.mi, top.nib}

// Constant keys watch only the resolved element (65='A', 85='U', 66='B').
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.managed.watch element %arg1 element [1, 0, 32, 65]
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.managed.watch element %arg1 element [1, 0, 130, 85]
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.managed.watch element %arg1 element [1, 0, 72, 66]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.managed.watch element %arg1 element [2, 0, 32, 16961]
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.managed.watch element %arg1 element [3, 0, 32, 5921370]
// Uncertain keys fall back to whole-array watches (no element table).
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-NOT: managed.watch element
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any %arg1,
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK-NOT: managed.watch element
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any %arg1, %arg2,

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v_mi <{hierarchical_name = "top.mi", lifetime = 1 : i32, name = "mi", node_id = 10 : i64, semantic_type = !mi}> {}
        talos.sv.symbol.variable @v_mw <{hierarchical_name = "top.mw", lifetime = 1 : i32, name = "mw", node_id = 11 : i64, semantic_type = !mw}> {}
        talos.sv.symbol.variable @v_mp <{hierarchical_name = "top.mp", lifetime = 1 : i32, name = "mp", node_id = 12 : i64, semantic_type = !mp}> {}
        talos.sv.symbol.variable @v_mu <{hierarchical_name = "top.mu", lifetime = 1 : i32, name = "mu", node_id = 13 : i64, semantic_type = !mu}> {}
        talos.sv.symbol.variable @v_nib <{hierarchical_name = "top.nib", lifetime = 1 : i32, name = "nib", node_id = 14 : i64, semantic_type = !b4}> {}
        talos.sv.symbol.variable @v_oi <{hierarchical_name = "top.oi", lifetime = 1 : i32, name = "oi", node_id = 15 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @v_ow <{hierarchical_name = "top.ow", lifetime = 1 : i32, name = "ow", node_id = 16 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @v_op <{hierarchical_name = "top.op", lifetime = 1 : i32, name = "op", node_id = 17 : i64, semantic_type = !pstruct}> {}
        talos.sv.symbol.variable @v_ou <{hierarchical_name = "top.ou", lifetime = 1 : i32, name = "ou", node_id = 18 : i64, semantic_type = !ustruct}> {}

        // unit_0: always_comb oi = mi[string'({4'h4, 4'h1})];
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.oi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.mi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mi, semantic_type = !mi}> {}
                talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 27 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 28 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h1", node_id = 29 : i64, semantic_type = !b4}> {}
                  }
                }
              }
            }
          }
        }

        // unit_1: always_comb ow = mw[string'({4{2'b01}})];
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !w130}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.ow", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_ow, semantic_type = !w130}> {}
              talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !w130}> {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.mw", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mw, semantic_type = !mw}> {}
                talos.sv.expression.conversion <{node_id = 36 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.replication <{node_id = 37 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 38 : i64, semantic_type = !int}> {}
                    talos.sv.expression.integer_literal <{constant_value = "2'b01", node_id = 39 : i64, semantic_type = !b2}> {}
                  }
                }
              }
            }
          }
        }

        // unit_2: always_comb op = mp[string'({4'h0, 4'h4, 4'h2})];
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !pstruct}> {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.op", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_op, semantic_type = !pstruct}> {}
              talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !pstruct}> {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.mp", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mp, semantic_type = !mp}> {}
                talos.sv.expression.conversion <{node_id = 46 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 47 : i64, semantic_type = !b12}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h0", node_id = 48 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 49 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h2", node_id = 50 : i64, semantic_type = !b4}> {}
                  }
                }
              }
            }
          }
        }

        // unit_3: always_comb ou = mu[{"A", "B"}];
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !ustruct}> {
              talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.ou", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_ou, semantic_type = !ustruct}> {}
              talos.sv.expression.element_select <{node_id = 64 : i64, semantic_type = !ustruct}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.mu", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mu, semantic_type = !mu}> {}
                talos.sv.expression.conversion <{node_id = 66 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 67 : i64, semantic_type = !b16}> {
                    talos.sv.expression.string_literal <{constant_value = "A", node_id = 68 : i64, semantic_type = !b8}> {}
                    talos.sv.expression.string_literal <{constant_value = "B", node_id = 69 : i64, semantic_type = !b8}> {}
                  }
                }
              }
            }
          }
        }

        // unit_4: always_comb oi = mi[{string'("A"), {4'h4, 4'h2}}];
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.oi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 74 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.mi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mi, semantic_type = !mi}> {}
                talos.sv.expression.concatenation <{node_id = 76 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.conversion <{node_id = 77 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.string_literal <{constant_value = "A", node_id = 78 : i64, semantic_type = !b8}> {}
                  }
                  talos.sv.expression.concatenation <{node_id = 79 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 80 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'h2", node_id = 81 : i64, semantic_type = !b4}> {}
                  }
                }
              }
            }
          }
        }

        // unit_5: always_comb oi = mi[{3{string'("Z")}}];
        talos.sv.symbol.procedural_block @p5 <{hierarchical_name = "top", node_id = 90 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.oi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 94 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.mi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mi, semantic_type = !mi}> {}
                talos.sv.expression.replication <{node_id = 96 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 97 : i64, semantic_type = !int}> {}
                  talos.sv.expression.conversion <{node_id = 98 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.string_literal <{constant_value = "Z", node_id = 99 : i64, semantic_type = !b8}> {}
                  }
                }
              }
            }
          }
        }

        // unit_6: always_comb oi = mi[string'({4'h4, 4'b000x})];
        talos.sv.symbol.procedural_block @p6 <{hierarchical_name = "top", node_id = 100 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 101 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.oi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 104 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "top.mi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mi, semantic_type = !mi}> {}
                talos.sv.expression.conversion <{node_id = 106 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 107 : i64, semantic_type = !l8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 108 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "4'b000x", node_id = 109 : i64, semantic_type = !l4}> {}
                  }
                }
              }
            }
          }
        }

        // unit_7: always_comb oi = mi[string'({4'h4, nib})];
        talos.sv.symbol.procedural_block @p7 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 111 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 112 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.oi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_oi, semantic_type = !int}> {}
              talos.sv.expression.element_select <{node_id = 114 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.mi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_mi, semantic_type = !mi}> {}
                talos.sv.expression.conversion <{node_id = 116 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.concatenation <{node_id = 117 : i64, semantic_type = !b8}> {
                    talos.sv.expression.integer_literal <{constant_value = "4'h4", node_id = 118 : i64, semantic_type = !b4}> {}
                    talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "top.nib", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_nib, semantic_type = !b4}> {}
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
