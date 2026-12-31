// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.3.5, 11.5.3, 25.5.4: a virtual-interface index
// with side effects is evaluated once per modport expression in always_comb,
// reads, blocking, nonblocking, and compound writes, while always_comb waits
// only for the handle array and the index input (25.9).

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %arg0: !simulation.context
// CHECK-SAME: %[[VIFS:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.virtual_interface<
// CHECK-SAME: %[[IDX:arg[0-9]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.context.storage %arg0[0]
// CHECK-NOT: simulation.context.storage %arg0[2]
// CHECK: simulation.call @unit_3(%arg0)
// CHECK-NOT: simulation.call @unit_3(
// CHECK: simulation.suspend.any %[[VIFS]], %[[IDX]], %{{.*}} edges [0, 0] to

// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.call @unit_3(%arg0)
// CHECK: simulation.ref.store %{{.+}} to %arg2
// CHECK: simulation.call @unit_3(%arg0)
// CHECK: simulation.ref.store
// CHECK: simulation.ref.store
// CHECK: simulation.call @unit_3(%arg0)
// CHECK: simulation.nba.enqueue
// CHECK: simulation.nba.enqueue
// CHECK: simulation.call @unit_3(%arg0)
// CHECK: simulation.ref.store
// CHECK: simulation.ref.store
// CHECK-NOT: simulation.call @unit_3(

!l1 = !talos.integral<1, false, true, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
!l4 = !talos.ranged_packed_array<3 : 0 x !l1>
!l8 = !talos.ranged_packed_array<7 : 0 x !l1>
!b8 = !talos.ranged_packed_array<7 : 0 x !b1>
!vif = !talos.virtual_interface<@r::@top::@i0, "">
!vrw = !talos.virtual_interface<@r::@top::@i0, "rw">
!vifs = !talos.ranged_unpacked_array<0 : 1 x !vrw>

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.instance @i0 <{node_id = 4 : i64}> {
          talos.sv.symbol.instance_body @I0 <{hierarchical_name = "top.i0", name = "I", node_id = 5 : i64}> attributes {virtual_interface_identity = @r::@top::@i0} {
            talos.sv.symbol.variable @a <{lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !l4}> {}
            talos.sv.symbol.variable @d <{lifetime = 1 : i32, name = "d", node_id = 7 : i64, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.instance @i1 <{node_id = 17 : i64}> {
          talos.sv.symbol.instance_body @I1 <{hierarchical_name = "top.i1", node_id = 18 : i64}> attributes {virtual_interface_identity = @r::@top::@i0} {
            talos.sv.symbol.variable @a <{hierarchical_name = "top.i1.a", lifetime = 1 : i32, name = "a", node_id = 19 : i64, semantic_type = !l4}> {}
            talos.sv.symbol.variable @d <{hierarchical_name = "top.i1.d", lifetime = 1 : i32, name = "d", node_id = 20 : i64, semantic_type = !l4}> {}
          }
        }
        talos.sv.symbol.variable @vifs <{hierarchical_name = "top.vifs", lifetime = 1 : i32, name = "vifs", node_id = 30 : i64, semantic_type = !vifs}> {
          talos.sv.expression.simple_assignment_pattern <{node_id = 31 : i64, semantic_type = !vifs}> {
            talos.sv.expression.conversion <{node_id = 32 : i64, semantic_type = !vrw}> {
              talos.sv.expression.arbitrary_symbol <{referenced_path = "top.i0", node_id = 33 : i64, referenced_symbol = @r::@t::@top::@i0, semantic_type = !vif}> {}
            }
            talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !vrw}> {
              talos.sv.expression.arbitrary_symbol <{referenced_path = "top.i1", node_id = 35 : i64, referenced_symbol = @r::@t::@top::@i1, semantic_type = !vif}> {}
            }
          }
        }
        talos.sv.symbol.variable @idx <{hierarchical_name = "top.idx", lifetime = 1 : i32, name = "idx", node_id = 36 : i64, semantic_type = !int}> {
          talos.sv.expression.integer_literal <{constant_value = "0", node_id = 37 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @calls <{hierarchical_name = "top.calls", lifetime = 1 : i32, name = "calls", node_id = 38 : i64, semantic_type = !int}> {
          talos.sv.expression.integer_literal <{constant_value = "0", node_id = 39 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 40 : i64, semantic_type = !l8}> {}
        talos.sv.symbol.variable @c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 41 : i64, semantic_type = !l2}> {}
        talos.sv.symbol.subroutine @f <{name = "f", node_id = 42 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 43 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
              talos.sv.expression.unary_op <{node_id = 45 : i64, operator_kind = 12 : i32, semantic_type = !int}> {
                talos.sv.expression.named_value <{referenced_path = "top.calls", node_id = 46 : i64, referenced_symbol = @r::@t::@top::@calls, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.return <{node_id = 47 : i64}> {
              talos.sv.expression.named_value <{referenced_path = "top.idx", node_id = 48 : i64, referenced_symbol = @r::@t::@top::@idx, semantic_type = !int}> {}
            }
          }
          talos.sv.symbol.variable @rv <{name = "rv", node_id = 49 : i64, semantic_type = !int}> {}
        }
        // always_comb: c = vifs[f()].p[1:0]
        talos.sv.symbol.procedural_block @comb <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !l2}> {
              talos.sv.expression.named_value <{referenced_path = "top.c", node_id = 53 : i64, referenced_symbol = @r::@t::@top::@c, semantic_type = !l2}> {}
              talos.sv.expression.range_select <{node_id = 54 : i64, selection_kind = 0 : i32, semantic_type = !l2}> {
                talos.sv.expression.member_access <{referenced_path = "top.I.rw.p", node_id = 55 : i64, referenced_symbol = @r::@t::@top::@I::@rw::@p, semantic_type = !l8}> attributes {virtual_interface_modport = "rw"} {
                  talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !vrw}> {
                    talos.sv.expression.named_value <{referenced_path = "top.vifs", node_id = 57 : i64, referenced_symbol = @r::@t::@top::@vifs, semantic_type = !vifs}> {}
                    talos.sv.expression.call <{constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, argument_count = 0 : i64, callee_name = "f", node_id = 58 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 59 : i64, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 60 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
        // initial: read, blocking write, nonblocking write, compound write.
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 61 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 62 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 63 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 64 : i64, semantic_type = !l8}> {
                talos.sv.expression.named_value <{referenced_path = "top.r", node_id = 65 : i64, referenced_symbol = @r::@t::@top::@r, semantic_type = !l8}> {}
                talos.sv.expression.member_access <{referenced_path = "top.I.rw.p", node_id = 66 : i64, referenced_symbol = @r::@t::@top::@I::@rw::@p, semantic_type = !l8}> attributes {virtual_interface_modport = "rw"} {
                  talos.sv.expression.element_select <{node_id = 67 : i64, semantic_type = !vrw}> {
                    talos.sv.expression.named_value <{referenced_path = "top.vifs", node_id = 68 : i64, referenced_symbol = @r::@t::@top::@vifs, semantic_type = !vifs}> {}
                    talos.sv.expression.call <{constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, argument_count = 0 : i64, callee_name = "f", node_id = 69 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !l8}> {
                talos.sv.expression.member_access <{referenced_path = "top.I.rw.o", node_id = 72 : i64, referenced_symbol = @r::@t::@top::@I::@rw::@o, semantic_type = !l8}> attributes {virtual_interface_modport = "rw"} {
                  talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !vrw}> {
                    talos.sv.expression.named_value <{referenced_path = "top.vifs", node_id = 74 : i64, referenced_symbol = @r::@t::@top::@vifs, semantic_type = !vifs}> {}
                    talos.sv.expression.call <{constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, argument_count = 0 : i64, callee_name = "f", node_id = 75 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                  }
                }
                talos.sv.expression.conversion <{node_id = 76 : i64, semantic_type = !l8}> {
                  talos.sv.expression.integer_literal <{constant_value = "8'd53", node_id = 77 : i64, semantic_type = !b8}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 78 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 79 : i64, semantic_type = !l8}> {
                talos.sv.expression.member_access <{referenced_path = "top.I.rw.o", node_id = 80 : i64, referenced_symbol = @r::@t::@top::@I::@rw::@o, semantic_type = !l8}> attributes {virtual_interface_modport = "rw"} {
                  talos.sv.expression.element_select <{node_id = 81 : i64, semantic_type = !vrw}> {
                    talos.sv.expression.named_value <{referenced_path = "top.vifs", node_id = 82 : i64, referenced_symbol = @r::@t::@top::@vifs, semantic_type = !vifs}> {}
                    talos.sv.expression.call <{constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, argument_count = 0 : i64, callee_name = "f", node_id = 83 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "8'd70", node_id = 85 : i64, semantic_type = !l8}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, operator_kind = 0 : i32, semantic_type = !l8}> {
                talos.sv.expression.member_access <{referenced_path = "top.I.rw.o", node_id = 88 : i64, referenced_symbol = @r::@t::@top::@I::@rw::@o, semantic_type = !l8}> attributes {virtual_interface_modport = "rw"} {
                  talos.sv.expression.element_select <{node_id = 89 : i64, semantic_type = !vrw}> {
                    talos.sv.expression.named_value <{referenced_path = "top.vifs", node_id = 90 : i64, referenced_symbol = @r::@t::@top::@vifs, semantic_type = !vifs}> {}
                    talos.sv.expression.call <{constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, argument_count = 0 : i64, callee_name = "f", node_id = 91 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                  }
                }
                talos.sv.expression.binary_op <{node_id = 92 : i64, operator_kind = 0 : i32, semantic_type = !l8}> {
                  talos.sv.expression.l_value_reference <{node_id = 93 : i64, semantic_type = !l8}> {}
                  talos.sv.expression.integer_literal <{constant_value = "8'd17", node_id = 95 : i64, semantic_type = !l8}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @I <{name = "I", node_id = 96 : i64}> attributes {virtual_interface_identity = @r::@top::@i0} {
          talos.sv.symbol.variable @a <{hierarchical_name = "top.I.a", lifetime = 1 : i32, name = "a", node_id = 97 : i64, semantic_type = !l4}> {}
          talos.sv.symbol.variable @d <{hierarchical_name = "top.I.d", lifetime = 1 : i32, name = "d", node_id = 98 : i64, semantic_type = !l4}> {}
          talos.sv.symbol.modport @rw <{name = "rw", node_id = 99 : i64}> {
            talos.sv.symbol.modport_port @p <{node_id = 100 : i64, semantic_type = !l8}> {
              talos.sv.expression.concatenation <{node_id = 101 : i64, semantic_type = !l8}> {
                talos.sv.expression.named_value <{referenced_path = "top.I.a", node_id = 102 : i64, referenced_symbol = @r::@t::@top::@I::@a, semantic_type = !l4}> {}
                talos.sv.expression.named_value <{referenced_path = "top.I.d", node_id = 103 : i64, referenced_symbol = @r::@t::@top::@I::@d, semantic_type = !l4}> {}
              }
            }
            talos.sv.symbol.modport_port @o <{node_id = 104 : i64, semantic_type = !l8}> {
              talos.sv.expression.concatenation <{node_id = 105 : i64, semantic_type = !l8}> {
                talos.sv.expression.named_value <{referenced_path = "top.I.a", node_id = 106 : i64, referenced_symbol = @r::@t::@top::@I::@a, semantic_type = !l4}> {}
                talos.sv.expression.named_value <{referenced_path = "top.I.d", node_id = 107 : i64, referenced_symbol = @r::@t::@top::@I::@d, semantic_type = !l4}> {}
              }
            }
          }
        }
      }
    }
  }
}
