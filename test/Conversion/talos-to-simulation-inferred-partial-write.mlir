// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// A partial write below a container or element read keeps the whole container
// or element without cloning it and suppresses the block's own writes
// (IEEE 1800-2023 9.2.2.2.1, 11.5.3).
// Covers 2-state <=64 (queue), 4-state >128 (dynarray), 72b packed struct
// (queue), unpacked struct (queue), unpacked union (assoc), nested queue,
// and always_latch.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!b8 = !talos.ranged_packed_array<7 : 0 x !bit>
!w130 = !talos.ranged_packed_array<129 : 0 x !logic>
!u64 = !talos.ranged_packed_array<63 : 0 x !bit>
!ps = !talos.source_aggregate<"top", true, false, false, false, false, false, 72, 72, 72, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 8 : i64, type = !u64}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b8}]>
!us = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !int}]>
!uu = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !long}]>
!q8 = !talos.queue<!b8, 0>
!d130 = !talos.dynarray<!w130>
!qps = !talos.queue<!ps, 0>
!qus = !talos.queue<!us, 0>
!muu = !talos.assoc<!int, !uu, false>
!row = !talos.queue<!int, 0>
!nested = !talos.queue<!row, 0>

// NAMES: always_comb {top.i, top.nq, top.q8}
// NAMES-NEXT: always_comb {top.d130[0], top.q8[0], top.qps[0]}
// NAMES-NEXT: always_comb {top.muu[0], top.qus[0]}
// NAMES-NEXT: always_latch {top.i, top.nq[0]}

// Dynamic reads + partial writes (queue and nested queue): watch containers
// directly with self-write suppression and no clone.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Partial write before whole-element read (8b 2-state, 130b 4-state, 72b packed
// struct): element watches keep full element widths with self-write suppression.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK-DAG: simulation.managed.watch element {{.*}} element [0, 0, 8]
// CHECK-DAG: simulation.managed.watch element {{.*}} element [0, 0, 130]
// CHECK-DAG: simulation.managed.watch element {{.*}} element [0, 0, 72]
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Partial member write before whole-element read on unpacked struct/union:
// observer watch without invalid bit width.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK: simulation.suspend.observe {{.*}} {schedule.own_updates_ignored_wait}

// Nested queue element in always_latch: watches enclosing container, no clone.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.type.packed_struct_type @tps <{node_id = 5 : i64, semantic_type = !ps}> {
          talos.sv.symbol.field @hi <{bit_offset = 8 : i64, field_index = 0 : i64, node_id = 6 : i64}> {}
          talos.sv.symbol.field @lo <{bit_offset = 0 : i64, field_index = 1 : i64, node_id = 7 : i64}> {}
        }
        talos.sv.type.unpacked_struct_type @tus <{node_id = 8 : i64, semantic_type = !us}> {
          talos.sv.symbol.field @a <{bit_offset = 0 : i64, field_index = 0 : i64, node_id = 9 : i64}> {}
          talos.sv.symbol.field @b <{bit_offset = 32 : i64, field_index = 1 : i64, node_id = 10 : i64}> {}
        }
        talos.sv.type.unpacked_union_type @tuu <{node_id = 11 : i64, semantic_type = !uu}> {
          talos.sv.symbol.field @a <{bit_offset = 0 : i64, field_index = 0 : i64, node_id = 12 : i64}> {}
          talos.sv.symbol.field @b <{bit_offset = 0 : i64, field_index = 1 : i64, node_id = 13 : i64}> {}
        }
        talos.sv.symbol.variable @i <{lifetime = 1 : i32, name = "i", node_id = 14 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @q8 <{lifetime = 1 : i32, name = "q8", node_id = 15 : i64, semantic_type = !q8}> {}
        talos.sv.symbol.variable @d130 <{lifetime = 1 : i32, name = "d130", node_id = 16 : i64, semantic_type = !d130}> {}
        talos.sv.symbol.variable @qps <{lifetime = 1 : i32, name = "qps", node_id = 17 : i64, semantic_type = !qps}> {}
        talos.sv.symbol.variable @qus <{lifetime = 1 : i32, name = "qus", node_id = 18 : i64, semantic_type = !qus}> {}
        talos.sv.symbol.variable @muu <{lifetime = 1 : i32, name = "muu", node_id = 19 : i64, semantic_type = !muu}> {}
        talos.sv.symbol.variable @nq <{lifetime = 1 : i32, name = "nq", node_id = 20 : i64, semantic_type = !nested}> {}
        talos.sv.symbol.variable @o1 <{lifetime = 1 : i32, name = "o1", node_id = 22 : i64, semantic_type = !b8}> {}
        talos.sv.symbol.variable @o2 <{lifetime = 1 : i32, name = "o2", node_id = 23 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @o3 <{lifetime = 1 : i32, name = "o3", node_id = 24 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.variable @o4 <{lifetime = 1 : i32, name = "o4", node_id = 25 : i64, semantic_type = !us}> {}
        talos.sv.symbol.variable @o5 <{lifetime = 1 : i32, name = "o5", node_id = 26 : i64, semantic_type = !uu}> {}

        // unit_0: always_comb begin q8[0][0] = q8[i][1]; nq[0][0] = nq[i][1]; end
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !b8}> {
                    talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.q8", referenced_symbol = @r::@t::@b::@q8, semantic_type = !q8}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 37 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 38 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 39 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 40 : i64, semantic_type = !b8}> {
                    talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.q8", referenced_symbol = @r::@t::@b::@q8, semantic_type = !q8}> {}
                    talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 43 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 46 : i64, semantic_type = !int}> {
                  talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !row}> {
                    talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.nq", referenced_symbol = @r::@t::@b::@nq, semantic_type = !nested}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 49 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 50 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 51 : i64, semantic_type = !int}> {
                  talos.sv.expression.element_select <{node_id = 52 : i64, semantic_type = !row}> {
                    talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.nq", referenced_symbol = @r::@t::@b::@nq, semantic_type = !nested}> {}
                    talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 55 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_1: partial write before whole read for 8b, 130b 4-state, and 72b packed struct.
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 61 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 63 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 64 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 65 : i64, semantic_type = !b8}> {
                    talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.q8", referenced_symbol = @r::@t::@b::@q8, semantic_type = !q8}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 67 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 68 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 69 : i64, semantic_type = !bit}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !b8}> {
                talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.o1", referenced_symbol = @r::@t::@b::@o1, semantic_type = !b8}> {}
                talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !b8}> {
                  talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.q8", referenced_symbol = @r::@t::@b::@q8, semantic_type = !q8}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 75 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 77 : i64, semantic_type = !logic}> {
                talos.sv.expression.element_select <{node_id = 78 : i64, semantic_type = !logic}> {
                  talos.sv.expression.element_select <{node_id = 79 : i64, semantic_type = !w130}> {
                    talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.d130", referenced_symbol = @r::@t::@b::@d130, semantic_type = !d130}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 81 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 82 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 83 : i64, semantic_type = !logic}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 84 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 85 : i64, semantic_type = !w130}> {
                talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.o2", referenced_symbol = @r::@t::@b::@o2, semantic_type = !w130}> {}
                talos.sv.expression.element_select <{node_id = 87 : i64, semantic_type = !w130}> {
                  talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.d130", referenced_symbol = @r::@t::@b::@d130, semantic_type = !d130}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 89 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 90 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 91 : i64, semantic_type = !b8}> {
                talos.sv.expression.member_access <{node_id = 92 : i64, referenced_path = "top.lo", referenced_symbol = @r::@t::@b::@tps::@lo, semantic_type = !b8}> attributes {field_ordinal = 1 : i64} {
                  talos.sv.expression.element_select <{node_id = 93 : i64, semantic_type = !ps}> {
                    talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.qps", referenced_symbol = @r::@t::@b::@qps, semantic_type = !qps}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 95 : i64, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "8'd1", node_id = 96 : i64, semantic_type = !b8}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 97 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 98 : i64, semantic_type = !ps}> {
                talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "top.o3", referenced_symbol = @r::@t::@b::@o3, semantic_type = !ps}> {}
                talos.sv.expression.element_select <{node_id = 100 : i64, semantic_type = !ps}> {
                  talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.qps", referenced_symbol = @r::@t::@b::@qps, semantic_type = !qps}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 102 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_2: partial member write before whole read for unpacked struct and union.
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 111 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 112 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 113 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 114 : i64, referenced_path = "top.a", referenced_symbol = @r::@t::@b::@tus::@a, semantic_type = !int}> attributes {field_ordinal = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 115 : i64, semantic_type = !us}> {
                    talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.qus", referenced_symbol = @r::@t::@b::@qus, semantic_type = !qus}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 117 : i64, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 118 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 119 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 120 : i64, semantic_type = !us}> {
                talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "top.o4", referenced_symbol = @r::@t::@b::@o4, semantic_type = !us}> {}
                talos.sv.expression.element_select <{node_id = 122 : i64, semantic_type = !us}> {
                  talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.qus", referenced_symbol = @r::@t::@b::@qus, semantic_type = !qus}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 124 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 132 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 133 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 134 : i64, referenced_path = "top.ua", referenced_symbol = @r::@t::@b::@tuu::@a, semantic_type = !int}> attributes {field_ordinal = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 135 : i64, semantic_type = !uu}> {
                    talos.sv.expression.named_value <{node_id = 136 : i64, referenced_path = "top.muu", referenced_symbol = @r::@t::@b::@muu, semantic_type = !muu}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 137 : i64, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 138 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 139 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 140 : i64, semantic_type = !uu}> {
                talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.o5", referenced_symbol = @r::@t::@b::@o5, semantic_type = !uu}> {}
                talos.sv.expression.element_select <{node_id = 142 : i64, semantic_type = !uu}> {
                  talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "top.muu", referenced_symbol = @r::@t::@b::@muu, semantic_type = !muu}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 144 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_3: always_latch nq[0][0] = nq[0][i];
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 170 : i64, procedure_kind = 4 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 171 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 172 : i64, semantic_type = !int}> {
              talos.sv.expression.element_select <{node_id = 173 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 174 : i64, semantic_type = !row}> {
                  talos.sv.expression.named_value <{node_id = 175 : i64, referenced_path = "top.nq", referenced_symbol = @r::@t::@b::@nq, semantic_type = !nested}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 176 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 177 : i64, semantic_type = !int}> {}
              }
              talos.sv.expression.element_select <{node_id = 178 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 179 : i64, semantic_type = !row}> {
                  talos.sv.expression.named_value <{node_id = 180 : i64, referenced_path = "top.nq", referenced_symbol = @r::@t::@b::@nq, semantic_type = !nested}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 181 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.named_value <{node_id = 182 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
              }
            }
          }
        }
      }
    }
  }
}
