// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Invalid constant selections read nothing for always_comb, but in @* the
// identifier still counts with its whole variable (9.2.2.2.1, 9.4.2.2).
// In @*, a packed union with any ordinary read widens to the whole variable;
// only a union read solely through converting members keeps its converted
// comparison (7.3.1, 9.4.2.2).

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!v4 = !talos.ranged_packed_array<3 : 0 x !bit>
!v2 = !talos.ranged_packed_array<1 : 0 x !bit>
!w130 = !talos.ranged_packed_array<129 : 0 x !logic>
!w6 = !talos.ranged_packed_array<5 : 0 x !logic>
!qint = !talos.queue<!int, 0>
!b130 = !talos.ranged_packed_array<129 : 0 x !bit>
!puni = !talos.source_aggregate<"top", true, true, false, false, true, false, 130, 130, 130, 0, [{name = "c", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !b130}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !w130}]>

// NAMES: @* {top.q, top.v, top.w}
// NAMES-NEXT: always_comb {}
// NAMES-NEXT: @* {top.u}
// NAMES-NEXT: @* {top.u bits<7+1>}
// NAMES-NEXT: always_comb {top.u bits<7+1>, top.u<4+1>}

// @* with invalid slices/negative queue index waits on whole v, w, q.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.any {{.*}} edges [0, 0, 0]
// always_comb with only invalid selections returns without waiting.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
// @* with mixed converting + raw union read watches whole union directly.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.change %arg1 to
// @* with converting-only union read watches only the converted bit.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[BIT:.*]] = simulation.ref.extract %arg1 from 7
// CHECK: simulation.suspend.any %[[BIT]] edges [4]
// always_comb keeps both raw and converted spans.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-DAG: simulation.ref.extract %arg1 from 4
// CHECK-DAG: simulation.ref.extract %arg1 from 7
// CHECK: simulation.suspend.any {{.*}} edges [0, 4]

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.packed_union_type @t_u <{hierarchical_name = "top", node_id = 5 : i64, semantic_type = !puni}> {
          talos.sv.symbol.field @f_c <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.c", name = "c", node_id = 6 : i64, semantic_type = !b130}> {}
          talos.sv.symbol.field @f_r <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.r", name = "r", node_id = 7 : i64, semantic_type = !w130}> {}
        }
        talos.sv.symbol.variable @v_v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !v4}> {}
        talos.sv.symbol.variable @v_w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 9 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @v_q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 10 : i64, semantic_type = !qint}> {}
        talos.sv.symbol.variable @v_u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 11 : i64, semantic_type = !puni}> {}
        talos.sv.symbol.variable @v_o0 <{hierarchical_name = "top.o0", lifetime = 1 : i32, name = "o0", node_id = 12 : i64, semantic_type = !v2}> {}
        talos.sv.symbol.variable @v_o1 <{hierarchical_name = "top.o1", lifetime = 1 : i32, name = "o1", node_id = 13 : i64, semantic_type = !w6}> {}
        talos.sv.symbol.variable @v_o2 <{hierarchical_name = "top.o2", lifetime = 1 : i32, name = "o2", node_id = 14 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @v_b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 15 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v_l <{hierarchical_name = "top.l", lifetime = 1 : i32, name = "l", node_id = 16 : i64, semantic_type = !logic}> {}

        // unit_0: always @* begin o0 = v[7:6]; o1 = w[140:135]; o2 = q[-1]; end
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 21 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 22 : i64}> {}
            talos.sv.statement.list <{node_id = 23 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !v2}> {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.o0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o0, semantic_type = !v2}> {}
                  talos.sv.expression.range_select <{node_id = 27 : i64, selection_kind = 0 : i32, semantic_type = !v2}> {
                    talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_v, semantic_type = !v4}> {}
                    talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !int}> {}
                    talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 30 : i64, semantic_type = !int}> {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !w6}> {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.o1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o1, semantic_type = !w6}> {}
                  talos.sv.expression.range_select <{node_id = 34 : i64, selection_kind = 0 : i32, semantic_type = !w6}> {
                    talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_w, semantic_type = !w130}> {}
                    talos.sv.expression.integer_literal <{constant_value = "140", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !int}> {}
                    talos.sv.expression.integer_literal <{constant_value = "135", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !int}> {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.o2", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o2, semantic_type = !int}> {}
                  talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !int}> {
                    talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q, semantic_type = !qint}> {}
                    talos.sv.expression.integer_literal <{constant_value = "-1", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
          }
        }

        // unit_1: always_comb begin o0 = v[7:6]; o1 = w[140:135]; o2 = q[-1]; end
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 51 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 53 : i64, semantic_type = !v2}> {
                talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.o0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o0, semantic_type = !v2}> {}
                talos.sv.expression.range_select <{node_id = 55 : i64, selection_kind = 0 : i32, semantic_type = !v2}> {
                  talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_v, semantic_type = !v4}> {}
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !int}> {}
                  talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 59 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 60 : i64, semantic_type = !w6}> {
                talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.o1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o1, semantic_type = !w6}> {}
                talos.sv.expression.range_select <{node_id = 62 : i64, selection_kind = 0 : i32, semantic_type = !w6}> {
                  talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_w, semantic_type = !w130}> {}
                  talos.sv.expression.integer_literal <{constant_value = "140", is_declared_unsized = true, node_id = 64 : i64, semantic_type = !int}> {}
                  talos.sv.expression.integer_literal <{constant_value = "135", is_declared_unsized = true, node_id = 65 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 66 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 67 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.o2", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o2, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 69 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q, semantic_type = !qint}> {}
                  talos.sv.expression.integer_literal <{constant_value = "-1", is_declared_unsized = true, node_id = 71 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_2: always @* begin b = u.c[7]; l = u.r[4]; end
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 80 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 81 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 82 : i64}> {}
            talos.sv.statement.list <{node_id = 83 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 84 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 85 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !bit}> {}
                  talos.sv.expression.element_select <{node_id = 87 : i64, semantic_type = !bit}> {
                    talos.sv.expression.member_access <{node_id = 88 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_u::@f_c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_u, semantic_type = !puni}> {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 90 : i64, semantic_type = !int}> {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !logic}> {
                  talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_l, semantic_type = !logic}> {}
                  talos.sv.expression.element_select <{node_id = 94 : i64, semantic_type = !logic}> {
                    talos.sv.expression.member_access <{node_id = 95 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_u::@f_r, semantic_type = !w130}> attributes {field_ordinal = 1 : i64, member_name = "r", packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_u, semantic_type = !puni}> {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 97 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
          }
        }

        // unit_3: always @* b = u.c[7];
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 100 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 101 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 102 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 103 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 104 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 106 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 107 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_u::@f_c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_u, semantic_type = !puni}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 109 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_4: always_comb begin b = u.c[7]; l = u.r[4]; end
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 111 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 112 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 113 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 115 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 116 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_u::@f_c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_u, semantic_type = !puni}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 118 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 119 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 120 : i64, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_l, semantic_type = !logic}> {}
                talos.sv.expression.element_select <{node_id = 122 : i64, semantic_type = !logic}> {
                  talos.sv.expression.member_access <{node_id = 123 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_u::@f_r, semantic_type = !w130}> attributes {field_ordinal = 1 : i64, member_name = "r", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_u, semantic_type = !puni}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 125 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
