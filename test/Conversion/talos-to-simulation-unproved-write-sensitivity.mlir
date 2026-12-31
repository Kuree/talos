// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 9.2.2.2.1, 11.5.3. An always_comb write whose address is not proved excludes
// nothing and marks the wait to suppress active self-wakeup when it may
// overlap a watched input. Covered across packed/unpacked arrays (<=64, >64,
// >128 bits, 2-state and 4-state), structs, unions, queues, associative
// arrays, and ref/callee writes, plus a disjoint static-prefix negative case.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!w65 = !talos.ranged_packed_array<64 : 0 x !logic>
!w129 = !talos.ranged_packed_array<128 : 0 x !bit>
!p4 = !talos.ranged_packed_array<3 : 0 x !logic>
!p2x65 = !talos.ranged_packed_array<1 : 0 x !w65>
!p2x129 = !talos.ranged_packed_array<1 : 0 x !w129>
!u2x65 = !talos.ranged_unpacked_array<0 : 1 x !w65>
!u2x129 = !talos.ranged_unpacked_array<0 : 1 x !w129>
!ps = !talos.source_aggregate<"PS", true, false, false, false, false, false, 66, 66, 66, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, type = !w65},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !bit}]>
!uu = !talos.source_aggregate<"UU", false, true, false, false, false, false, 0, 129, 129, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w129}]>
!ps_arr = !talos.ranged_unpacked_array<0 : 1 x !ps>
!uu_arr = !talos.ranged_unpacked_array<0 : 1 x !uu>
!queue = !talos.queue<!int, 0>
!assoc = !talos.assoc<!int, !int, false>
!u2 = !talos.ranged_unpacked_array<0 : 1 x !int>
!u2x2 = !talos.ranged_unpacked_array<0 : 1 x !u2>

// NAMES: always_comb {top.i, top.p2x129<0+129>, top.p2x65<0+65>, top.p4<0+1>, top.psa bits<0+1>, top.u2x129<0+129>, top.u2x65<0+65>, top.uua<0+129>}
// NAMES-NEXT: always_comb {top.aa[0], top.i, top.q[0]}
// NAMES-NEXT: always_comb {top.i, top.u2x65<0+65>}
// NAMES-NEXT: always_comb {top.banks<0+64>, top.i}

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @i <{lifetime = 1 : i32, name = "i", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @p4 <{lifetime = 1 : i32, name = "p4", node_id = 5 : i64, semantic_type = !p4}> {}
        talos.sv.symbol.variable @p2x65 <{lifetime = 1 : i32, name = "p2x65", node_id = 6 : i64, semantic_type = !p2x65}> {}
        talos.sv.symbol.variable @p2x129 <{lifetime = 1 : i32, name = "p2x129", node_id = 7 : i64, semantic_type = !p2x129}> {}
        talos.sv.symbol.variable @u2x65 <{lifetime = 1 : i32, name = "u2x65", node_id = 8 : i64, semantic_type = !u2x65}> {}
        talos.sv.symbol.variable @u2x129 <{lifetime = 1 : i32, name = "u2x129", node_id = 9 : i64, semantic_type = !u2x129}> {}
        talos.sv.symbol.variable @psa <{lifetime = 1 : i32, name = "psa", node_id = 10 : i64, semantic_type = !ps_arr}> {}
        talos.sv.symbol.variable @uua <{lifetime = 1 : i32, name = "uua", node_id = 11 : i64, semantic_type = !uu_arr}> {}
        talos.sv.symbol.variable @q <{lifetime = 1 : i32, name = "q", node_id = 12 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @aa <{lifetime = 1 : i32, name = "aa", node_id = 13 : i64, semantic_type = !assoc}> {}
        talos.sv.symbol.variable @banks <{lifetime = 1 : i32, name = "banks", node_id = 14 : i64, semantic_type = !u2x2}> {}
        talos.sv.symbol.variable @outb <{lifetime = 1 : i32, name = "outb", node_id = 15 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @out129 <{lifetime = 1 : i32, name = "out129", node_id = 16 : i64, semantic_type = !w129}> {}
        talos.sv.symbol.variable @out65 <{lifetime = 1 : i32, name = "out65", node_id = 18 : i64, semantic_type = !w65}> {}

        talos.sv.symbol.subroutine @set_ref <{hierarchical_name = "top.set_ref", name = "set_ref", node_id = 19 : i64, semantic_type = !talos.subroutine<(!w65) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !w65}> {
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.set_ref.dst", referenced_symbol = @r::@t::@b::@set_ref::@dst, semantic_type = !w65}> {}
              talos.sv.expression.integer_literal <{constant_value = "65'd1", node_id = 23 : i64, semantic_type = !w65}> {}
            }
          }
          talos.sv.symbol.formal_argument @dst <{direction = 3 : i32, hierarchical_name = "top.set_ref.dst", name = "dst", node_id = 24 : i64, semantic_type = !w65}> {}
        }

        // Direct dynamic-index writes across packed/unpacked arrays (4b/65b/129b,
        // 2-state and 4-state), packed struct array, and unpacked union array.
        // CHECK-LABEL: simulation.func private @unit_1(
        // CHECK: simulation.suspend.any {{.*}}schedule.procedural_event_wait
        talos.sv.symbol.procedural_block @direct <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !logic}> {
                talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !logic}> {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.p4", referenced_symbol = @r::@t::@b::@p4, semantic_type = !p4}> {}
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 37 : i64, semantic_type = !logic}> {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.p4", referenced_symbol = @r::@t::@b::@p4, semantic_type = !p4}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 39 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !w65}> {
                talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.p2x65", referenced_symbol = @r::@t::@b::@p2x65, semantic_type = !p2x65}> {}
                  talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 46 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.p2x65", referenced_symbol = @r::@t::@b::@p2x65, semantic_type = !p2x65}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 48 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !w129}> {
                talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !w129}> {
                  talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.p2x129", referenced_symbol = @r::@t::@b::@p2x129, semantic_type = !p2x129}> {}
                  talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !w129}> {
                  talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.p2x129", referenced_symbol = @r::@t::@b::@p2x129, semantic_type = !p2x129}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 58 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !w65}> {
                talos.sv.expression.element_select <{node_id = 63 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.u2x65", referenced_symbol = @r::@t::@b::@u2x65, semantic_type = !u2x65}> {}
                  talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 66 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.u2x65", referenced_symbol = @r::@t::@b::@u2x65, semantic_type = !u2x65}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 68 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !w129}> {
                talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !w129}> {
                  talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.u2x129", referenced_symbol = @r::@t::@b::@u2x129, semantic_type = !u2x129}> {}
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 76 : i64, semantic_type = !w129}> {
                  talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.u2x129", referenced_symbol = @r::@t::@b::@u2x129, semantic_type = !u2x129}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 78 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 82 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 83 : i64, semantic_type = !w65}> {
                talos.sv.expression.member_access <{node_id = 84 : i64, referenced_path = "top.a", referenced_symbol = @r::@t::@b::@pst::@psa_a, semantic_type = !w65}> attributes {field_ordinal = 0 : i64, packed_offset = 1 : i64} {
                  talos.sv.expression.element_select <{node_id = 85 : i64, semantic_type = !ps}> {
                    talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.psa", referenced_symbol = @r::@t::@b::@psa, semantic_type = !ps_arr}> {}
                    talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "65'd1", node_id = 88 : i64, semantic_type = !w65}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 89 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 90 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "top.outb", referenced_symbol = @r::@t::@b::@outb, semantic_type = !bit}> {}
                talos.sv.expression.member_access <{node_id = 92 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@b::@pst::@psa_b, semantic_type = !bit}> attributes {field_ordinal = 1 : i64, packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 93 : i64, semantic_type = !ps}> {
                    talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.psa", referenced_symbol = @r::@t::@b::@psa, semantic_type = !ps_arr}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 95 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 102 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 103 : i64, semantic_type = !int}> {
                talos.sv.expression.member_access <{node_id = 104 : i64, referenced_path = "top.a", referenced_symbol = @r::@t::@b::@uut::@uua_a, semantic_type = !int}> attributes {field_ordinal = 0 : i64, packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 105 : i64, semantic_type = !uu}> {
                    talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.uua", referenced_symbol = @r::@t::@b::@uua, semantic_type = !uu_arr}> {}
                    talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 108 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 109 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 110 : i64, semantic_type = !w129}> {
                talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "top.out129", referenced_symbol = @r::@t::@b::@out129, semantic_type = !w129}> {}
                talos.sv.expression.member_access <{node_id = 112 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@b::@uut::@uua_b, semantic_type = !w129}> attributes {field_ordinal = 1 : i64, packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 113 : i64, semantic_type = !uu}> {
                    talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "top.uua", referenced_symbol = @r::@t::@b::@uua, semantic_type = !uu_arr}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 115 : i64, semantic_type = !int}> {}
                  }
                }
              }
            }
          }
        }

        // Queue and associative array dynamic writes: suppress own updates too.
        // CHECK-LABEL: simulation.func private @unit_2(
        // CHECK: simulation.suspend.any {{.*}}schedule.own_updates_ignored_wait, schedule.procedural_event_wait
        talos.sv.symbol.procedural_block @containers <{hierarchical_name = "top", node_id = 120 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 121 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 122 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 123 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 124 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !queue}> {}
                  talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 127 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "top.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !queue}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 129 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 131 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 132 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 133 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.aa", referenced_symbol = @r::@t::@b::@aa, semantic_type = !assoc}> {}
                  talos.sv.expression.named_value <{node_id = 135 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
                talos.sv.expression.element_select <{node_id = 136 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.aa", referenced_symbol = @r::@t::@b::@aa, semantic_type = !assoc}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 138 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // Ref callee write through dynamic element: set_ref(u2x65[i]); out65 = u2x65[0].
        // CHECK-LABEL: simulation.func private @unit_3(
        // CHECK: simulation.suspend.any {{.*}}schedule.procedural_event_wait
        talos.sv.symbol.procedural_block @ref_call <{hierarchical_name = "top", node_id = 140 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 141 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 142 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "set_ref", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 143 : i64, referenced_path = "top.set_ref", referenced_symbol = @r::@t::@b::@set_ref, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 144 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 145 : i64, referenced_path = "top.u2x65", referenced_symbol = @r::@t::@b::@u2x65, semantic_type = !u2x65}> {}
                  talos.sv.expression.named_value <{node_id = 146 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 147 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 148 : i64, semantic_type = !w65}> {
                talos.sv.expression.named_value <{node_id = 149 : i64, referenced_path = "top.out65", referenced_symbol = @r::@t::@b::@out65, semantic_type = !w65}> {}
                talos.sv.expression.element_select <{node_id = 150 : i64, semantic_type = !w65}> {
                  talos.sv.expression.named_value <{node_id = 151 : i64, referenced_path = "top.u2x65", referenced_symbol = @r::@t::@b::@u2x65, semantic_type = !u2x65}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 152 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // Negative: disjoint static prefix before dynamic index (banks[1][i] = banks[0][i]).
        // CHECK-LABEL: simulation.func private @unit_4(
        // CHECK: simulation.suspend.any
        // CHECK-NOT: schedule.procedural_event_wait
        // CHECK-SAME: : !simulation.ref
        talos.sv.symbol.procedural_block @disjoint <{hierarchical_name = "top", node_id = 160 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 161 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 162 : i64, semantic_type = !int}> {
              talos.sv.expression.element_select <{node_id = 163 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 164 : i64, semantic_type = !u2}> {
                  talos.sv.expression.named_value <{node_id = 165 : i64, referenced_path = "top.banks", referenced_symbol = @r::@t::@b::@banks, semantic_type = !u2x2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 166 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.named_value <{node_id = 167 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
              }
              talos.sv.expression.element_select <{node_id = 168 : i64, semantic_type = !int}> {
                talos.sv.expression.element_select <{node_id = 169 : i64, semantic_type = !u2}> {
                  talos.sv.expression.named_value <{node_id = 170 : i64, referenced_path = "top.banks", referenced_symbol = @r::@t::@b::@banks, semantic_type = !u2x2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 171 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.named_value <{node_id = 172 : i64, referenced_path = "top.i", referenced_symbol = @r::@t::@b::@i, semantic_type = !int}> {}
              }
            }
          }
        }

        talos.sv.type.packed_struct_type @pst <{node_id = 180 : i64, semantic_type = !ps}> {
          talos.sv.symbol.field @psa_a <{bit_offset = 1 : i64, field_index = 0 : i64, name = "a", node_id = 181 : i64, semantic_type = !w65}> {}
          talos.sv.symbol.field @psa_b <{bit_offset = 0 : i64, field_index = 1 : i64, name = "b", node_id = 182 : i64, semantic_type = !bit}> {}
        }
        talos.sv.type.unpacked_union_type @uut <{node_id = 183 : i64, semantic_type = !uu}> {
          talos.sv.symbol.field @uua_a <{bit_offset = 0 : i64, field_index = 0 : i64, name = "a", node_id = 184 : i64, semantic_type = !int}> {}
          talos.sv.symbol.field @uua_b <{bit_offset = 0 : i64, field_index = 1 : i64, name = "b", node_id = 185 : i64, semantic_type = !w129}> {}
        }
      }
    }
  }
}
