// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// A partial write below a container or element read keeps the whole container
// or element without cloning it and suppresses the block's own writes
// (IEEE 1800-2023 9.2.2.2.1, 11.5.3).
//
// Covers 2-state <64 bits (queue), 4-state >128 bits (dynamic array),
// packed struct 72 bits (queue), unpacked struct (queue), unpacked union
// (assoc array), nested queue of queues, and always_latch.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!byte8 = !talos.ranged_packed_array<7 : 0 x !bit>
!wide130 = !talos.ranged_packed_array<129 : 0 x !logic>
!u64 = !talos.ranged_packed_array<63 : 0 x !bit>
!pstruct = !talos.source_aggregate<"top", true, false, false, false, false, false, 72, 72, 72, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !u64}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !byte8}]>
!ustruct = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!uunion = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !long}]>
!q8 = !talos.queue<!byte8, 0>
!d130 = !talos.dynarray<!wide130>
!qps = !talos.queue<!pstruct, 0>
!qus = !talos.queue<!ustruct, 0>
!muu = !talos.assoc<!int, !uunion, false>
!row = !talos.queue<!int, 0>
!nested = !talos.queue<!row, 0>

// NAMES: always_comb {top.i, top.q8}
// NAMES-NEXT: always_comb {top.q8[0]}
// NAMES-NEXT: always_comb {top.d130[0]}
// NAMES-NEXT: always_comb {top.qps[0]}
// NAMES-NEXT: always_comb {top.qus[0]}
// NAMES-NEXT: always_comb {top.muu[0]}
// NAMES-NEXT: always_comb {top.i, top.nq}
// NAMES-NEXT: always_latch {top.i, top.nq[0]}

// Dynamic read + partial write: watches container directly with self-write suppression, no clone.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Whole 8-bit element read + 1-bit write: element watch for all 8 bits.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK: simulation.managed.watch element {{.*}} element [0, 0, 8]
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Whole 130-bit 4-state element read + 1-bit write: element watch for all 130 bits.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK: simulation.managed.watch element {{.*}} element [0, 0, 130]
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Whole 72-bit packed struct element read + field write: element watch for all 72 bits.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK: simulation.managed.watch element {{.*}} element [0, 0, 72]
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Whole unpacked struct element read + member write: observer watch without invalid width.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK: simulation.suspend.observe {{.*}} {schedule.own_updates_ignored_wait}

// Whole unpacked union element read + member write: observer watch without invalid width.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK: simulation.suspend.observe {{.*}} {schedule.own_updates_ignored_wait}

// Nested queue read with dynamic outer index + inner write: watches outer container, no clone.
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

// Nested queue element in always_latch: watches enclosing container directly without cloning.
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK-SAME: simulation.passes_writable_reference
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.managed.watch container_size
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait}

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.packed_struct_type @t_ps <{hierarchical_name = "top", node_id = 5 : i64, semantic_type = !pstruct}> {
          talos.sv.symbol.field @f_hi <{bit_offset = 8 : i64, field_index = 0 : i64, hierarchical_name = "top.hi", name = "hi", node_id = 6 : i64, semantic_type = !u64}> {}
          talos.sv.symbol.field @f_lo <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.lo", name = "lo", node_id = 7 : i64, semantic_type = !byte8}> {}
        }
        talos.sv.type.unpacked_struct_type @t_us <{hierarchical_name = "top", node_id = 8 : i64, semantic_type = !ustruct}> {
          talos.sv.symbol.field @f_a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 9 : i64, semantic_type = !int}> {}
          talos.sv.symbol.field @f_b <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 10 : i64, semantic_type = !int}> {}
        }
        talos.sv.type.unpacked_union_type @t_uu <{hierarchical_name = "top", node_id = 11 : i64, semantic_type = !uunion}> {
          talos.sv.symbol.field @u_a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.ua", name = "a", node_id = 12 : i64, semantic_type = !int}> {}
          talos.sv.symbol.field @u_b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.ub", name = "b", node_id = 13 : i64, semantic_type = !long}> {}
        }
        talos.sv.symbol.variable @v_i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 14 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @v_q8 <{hierarchical_name = "top.q8", lifetime = 1 : i32, name = "q8", node_id = 15 : i64, semantic_type = !q8}> {}
        talos.sv.symbol.variable @v_d130 <{hierarchical_name = "top.d130", lifetime = 1 : i32, name = "d130", node_id = 16 : i64, semantic_type = !d130}> {}
        talos.sv.symbol.variable @v_qps <{hierarchical_name = "top.qps", lifetime = 1 : i32, name = "qps", node_id = 17 : i64, semantic_type = !qps}> {}
        talos.sv.symbol.variable @v_qus <{hierarchical_name = "top.qus", lifetime = 1 : i32, name = "qus", node_id = 18 : i64, semantic_type = !qus}> {}
        talos.sv.symbol.variable @v_muu <{hierarchical_name = "top.muu", lifetime = 1 : i32, name = "muu", node_id = 19 : i64, semantic_type = !muu}> {}
        talos.sv.symbol.variable @v_nq <{hierarchical_name = "top.nq", lifetime = 1 : i32, name = "nq", node_id = 20 : i64, semantic_type = !nested}> {}
        talos.sv.symbol.variable @v_o0 <{hierarchical_name = "top.o0", lifetime = 1 : i32, name = "o0", node_id = 21 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v_o1 <{hierarchical_name = "top.o1", lifetime = 1 : i32, name = "o1", node_id = 22 : i64, semantic_type = !byte8}> {}
        talos.sv.symbol.variable @v_o2 <{hierarchical_name = "top.o2", lifetime = 1 : i32, name = "o2", node_id = 23 : i64, semantic_type = !wide130}> {}
        talos.sv.symbol.variable @v_o3 <{hierarchical_name = "top.o3", lifetime = 1 : i32, name = "o3", node_id = 24 : i64, semantic_type = !pstruct}> {}
        talos.sv.symbol.variable @v_o4 <{hierarchical_name = "top.o4", lifetime = 1 : i32, name = "o4", node_id = 25 : i64, semantic_type = !ustruct}> {}
        talos.sv.symbol.variable @v_o5 <{hierarchical_name = "top.o5", lifetime = 1 : i32, name = "o5", node_id = 26 : i64, semantic_type = !uunion}> {}
        talos.sv.symbol.variable @v_o6 <{hierarchical_name = "top.o6", lifetime = 1 : i32, name = "o6", node_id = 27 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @v_o7 <{hierarchical_name = "top.o7", lifetime = 1 : i32, name = "o7", node_id = 28 : i64, semantic_type = !row}> {}

        // unit_0: always_comb begin o0 = q8[i][1]; q8[0][0] = 1'b1; end
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.o0", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o0, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 36 : i64, semantic_type = !byte8}> {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.q8", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q8, semantic_type = !q8}> {}
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_i, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.element_select <{node_id = 42 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !byte8}> {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.q8", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q8, semantic_type = !q8}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 45 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 47 : i64, semantic_type = !bit}> {}
              }
            }
          }
        }

        // unit_1: always_comb begin q8[0][0] = 1'b1; o1 = q8[0]; end
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 51 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 53 : i64, semantic_type = !bit}> {
                talos.sv.expression.element_select <{node_id = 54 : i64, semantic_type = !bit}> {
                  talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !byte8}> {
                    talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.q8", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q8, semantic_type = !q8}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 59 : i64, semantic_type = !bit}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 60 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !byte8}> {
                talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.o1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o1, semantic_type = !byte8}> {}
                talos.sv.expression.element_select <{node_id = 63 : i64, semantic_type = !byte8}> {
                  talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.q8", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q8, semantic_type = !q8}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 65 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_2: always_comb begin d130[0][0] = 1'b1; o2 = d130[0]; end
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 71 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, semantic_type = !logic}> {
                talos.sv.expression.element_select <{node_id = 74 : i64, semantic_type = !logic}> {
                  talos.sv.expression.element_select <{node_id = 75 : i64, semantic_type = !wide130}> {
                    talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.d130", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_d130, semantic_type = !d130}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 77 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 78 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 79 : i64, semantic_type = !logic}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 80 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 81 : i64, semantic_type = !wide130}> {
                talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.o2", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o2, semantic_type = !wide130}> {}
                talos.sv.expression.element_select <{node_id = 83 : i64, semantic_type = !wide130}> {
                  talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.d130", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_d130, semantic_type = !d130}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 85 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_3: always_comb begin qps[0].lo = 8'd1; o3 = qps[0]; end
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 90 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 91 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 92 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 93 : i64, semantic_type = !byte8}> {
                talos.sv.expression.member_access <{node_id = 94 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_ps::@f_lo, semantic_type = !byte8}> attributes {field_ordinal = 1 : i64, member_name = "lo", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 95 : i64, semantic_type = !pstruct}> {
                    talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.qps", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_qps, semantic_type = !qps}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 97 : i64, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "8'd1", node_id = 98 : i64, semantic_type = !byte8}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 99 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 100 : i64, semantic_type = !pstruct}> {
                talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.o3", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o3, semantic_type = !pstruct}> {}
                talos.sv.expression.element_select <{node_id = 102 : i64, semantic_type = !pstruct}> {
                  talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.qps", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_qps, semantic_type = !qps}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 104 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_4: always_comb begin qus[0].a = 1; o4 = qus[0]; end
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 111 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 112 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 113 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 114 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_us::@f_a, semantic_type = !int}> attributes {field_ordinal = 0 : i64, member_name = "a", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 115 : i64, semantic_type = !ustruct}> {
                    talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.qus", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_qus, semantic_type = !qus}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 117 : i64, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 118 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 119 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 120 : i64, semantic_type = !ustruct}> {
                talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "top.o4", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o4, semantic_type = !ustruct}> {}
                talos.sv.expression.element_select <{node_id = 122 : i64, semantic_type = !ustruct}> {
                  talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.qus", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_qus, semantic_type = !qus}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 124 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_5: always_comb begin muu[0].a = 1; o5 = muu[0]; end
        talos.sv.symbol.procedural_block @p5 <{hierarchical_name = "top", node_id = 130 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 131 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 132 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 133 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 134 : i64, referenced_path = "top.ua", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_uu::@u_a, semantic_type = !int}> attributes {field_ordinal = 0 : i64, member_name = "a", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 135 : i64, semantic_type = !uunion}> {
                    talos.sv.expression.named_value <{node_id = 136 : i64, referenced_path = "top.muu", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_muu, semantic_type = !muu}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 137 : i64, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 138 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 139 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 140 : i64, semantic_type = !uunion}> {
                talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.o5", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o5, semantic_type = !uunion}> {}
                talos.sv.expression.element_select <{node_id = 142 : i64, semantic_type = !uunion}> {
                  talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "top.muu", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_muu, semantic_type = !muu}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 144 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // unit_6: always_comb begin o6 = nq[i][1]; nq[0][0] = 1; end
        talos.sv.symbol.procedural_block @p6 <{hierarchical_name = "top", node_id = 150 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 151 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 152 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 153 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "top.o6", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o6, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 155 : i64, semantic_type = !int}> {
                  talos.sv.expression.element_select <{node_id = 156 : i64, semantic_type = !row}> {
                    talos.sv.expression.named_value <{node_id = 157 : i64, referenced_path = "top.nq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_nq, semantic_type = !nested}> {}
                    talos.sv.expression.named_value <{node_id = 158 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_i, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 159 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 160 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 161 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 162 : i64, semantic_type = !int}> {
                  talos.sv.expression.element_select <{node_id = 163 : i64, semantic_type = !row}> {
                    talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "top.nq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_nq, semantic_type = !nested}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 165 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 166 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 167 : i64, semantic_type = !int}> {}
              }
            }
          }
        }

        // unit_7: always_latch begin o6 = nq[0][i]; nq[0][0] = 1; end
        talos.sv.symbol.procedural_block @p7 <{hierarchical_name = "top", node_id = 170 : i64, procedure_kind = 4 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 171 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 172 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 173 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 174 : i64, referenced_path = "top.o6", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o6, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 175 : i64, semantic_type = !int}> {
                  talos.sv.expression.element_select <{node_id = 186 : i64, semantic_type = !row}> {
                    talos.sv.expression.named_value <{node_id = 176 : i64, referenced_path = "top.nq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_nq, semantic_type = !nested}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 177 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.named_value <{node_id = 187 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_i, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 178 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 179 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 180 : i64, semantic_type = !int}> {
                  talos.sv.expression.element_select <{node_id = 181 : i64, semantic_type = !row}> {
                    talos.sv.expression.named_value <{node_id = 182 : i64, referenced_path = "top.nq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_nq, semantic_type = !nested}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 183 : i64, semantic_type = !int}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 184 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 185 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
      }
    }
  }
}
