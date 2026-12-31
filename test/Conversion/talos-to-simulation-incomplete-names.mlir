// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s --check-prefix=REPORT

// A membership test has no dedicated read rule. always_comb and always_latch
// still wait only for the element that they read (9.2.2.2.1): with the whole
// array, two blocks that write different elements could wake each other for
// ever. @* names the whole array (9.4.2.2). A procedural assign and a force
// keep the entire named input, with reports as well (4.9.2).
// CHECK-DAG: always_comb {top.a<0+332>}
// CHECK-DAG: always_latch {top.a<0+332>}
// CHECK-DAG: @* {top.a}
// CHECK-DAG: assign {top.a}
// CHECK-DAG: force {top.a}
// REPORT-COUNT-2: simulation.reports_managed_reads

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!small = !talos.ranged_packed_array<7 : 0 x !bit>
!wide = !talos.ranged_packed_array<129 : 0 x !logic>
!pair = !talos.source_aggregate<"top", true, false, false, false, false, false, 72, 72, 72, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, type = !talos.ranged_packed_array<63 : 0 x !bit>},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !small}]>
!packed = !talos.source_aggregate<"top", true, true, false, false, false, false, 130, 130, 130, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !wide},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<129 : 0 x !bit>}]>
!overlay = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 72, 72, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !pair},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !small}]>
!record = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 332, 332, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !overlay},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_unpacked_array<0 : 1 x !packed>}]>

!bank = !talos.ranged_unpacked_array<0 : 1 x !record>
!int = !talos.integral<32, true, false, 31 : 0, int>

module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !bank}> {}
        talos.sv.symbol.variable @o0 <{hierarchical_name = "top.o0", lifetime = 1 : i32, name = "o0", node_id = 10 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.o0", referenced_symbol = @root::@top::@body::@o0, semantic_type = !bit}> {}
              talos.sv.expression.inside <{item_count = 1 : i64, node_id = 17 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 18 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 21 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @o1 <{hierarchical_name = "top.o1", lifetime = 1 : i32, name = "o1", node_id = 30 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 31 : i64, procedure_kind = 4 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.o1", referenced_symbol = @root::@top::@body::@o1, semantic_type = !bit}> {}
              talos.sv.expression.inside <{item_count = 1 : i64, node_id = 37 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 40 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @o2 <{hierarchical_name = "top.o2", lifetime = 1 : i32, name = "o2", node_id = 50 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 51 : i64, procedure_kind = 2 : i32}> {
          talos.sv.statement.timed <{node_id = 52 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 53 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.o2", referenced_symbol = @root::@top::@body::@o2, semantic_type = !bit}> {}
                talos.sv.expression.inside <{item_count = 1 : i64, node_id = 57 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 58 : i64, semantic_type = !record}> {
                    talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 60 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.element_select <{node_id = 61 : i64, semantic_type = !record}> {
                    talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 63 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @o3 <{hierarchical_name = "top.o3", lifetime = 1 : i32, name = "o3", node_id = 70 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 71 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.procedural_assign <{is_force = false, node_id = 74 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.o3", referenced_symbol = @root::@top::@body::@o3, semantic_type = !bit}> {}
              talos.sv.expression.inside <{item_count = 1 : i64, node_id = 77 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 78 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 80 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 81 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 83 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @o4 <{hierarchical_name = "top.o4", lifetime = 1 : i32, name = "o4", node_id = 90 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 91 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.procedural_assign <{is_force = true, node_id = 94 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 95 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.o4", referenced_symbol = @root::@top::@body::@o4, semantic_type = !bit}> {}
              talos.sv.expression.inside <{item_count = 1 : i64, node_id = 97 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 98 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 100 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 101 : i64, semantic_type = !record}> {
                  talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !bank}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 103 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
