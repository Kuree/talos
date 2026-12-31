// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s --check-prefix=WAIT

// A procedural continuous assignment follows the variable read through a
// virtual interface. Without a static path to the handle it watches that
// variable in every instance (empty root, or unit after a container)
// (IEEE 1800-2023 4.9.2, 10.6, 25.5.4, 25.9):
//   queue():  v[pick()].x         result(): h = two(); h.x
//   out():    give(h); h.x        port():   p.x (modport m)
//   inner():  v[0].sub.x          method(): v[0].get() -> sub.x
//   known():  h = v[k]; h.x

// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "t.v", {{[^>]*>[^>]*>}}, unit, "@r::@b::@a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "", {{[^>]*>[^>]*>}}, "@r::@b::@a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "", {{[^>]*>[^>]*>}}, "@r::@b::@a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "t.p", {{[^>]*>[^>]*>}}, "@r::@b::@a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "", {{[^>]*>[^>]*>}}, "@r::@b::@I::@sub\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: inferred_wait = [{{.*}}root = "t.a.sub.x"
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "t.v", {{[^>]*>[^>]*>}}, [{{[0-9]+}}], "@r::@b::@a\0Ax"]]

// WAIT: simulation.func private @t.$override.101(
// WAIT: %[[X:.*]] = simulation.context.storage %arg0[0] : !simulation.ref<i32>
// WAIT: cf.br ^[[LOOP:bb[0-9]+]](%[[X]] :
// WAIT: ^[[LOOP]](%[[SAME:.*]]: !simulation.ref<i32>):
// WAIT: simulation.suspend.any %arg2, %arg3, %[[SAME]],

!i = !talos.integral<32, true, false, 31 : 0, int>
!fi = !talos.subroutine<() -> !i, false>
!vi = !talos.virtual_interface<@r::@b::@a, "">
!qv = !talos.queue<!vi, 0>
!vm = !talos.virtual_interface<@r::@b::@a, "m">
!fv = !talos.subroutine<() -> !vi, false>

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{name = "t", node_id = 3 : i64}> {
        talos.sv.symbol.instance @a <{node_id = 4 : i64}> {
          talos.sv.symbol.instance_body @I <{name = "I", node_id = 5 : i64}> attributes {virtual_interface_identity = @r::@b::@a} {
            talos.sv.symbol.variable @ax <{hierarchical_name = "t.a.x", lifetime = 1 : i32, name = "x", node_id = 6 : i64, semantic_type = !i}> {}
            talos.sv.symbol.instance @sub <{name = "sub", node_id = 7 : i64}> {
              talos.sv.symbol.instance_body @S <{name = "Sub", node_id = 8 : i64}> attributes {virtual_interface_identity = @r::@b::@I::@sub} {
                talos.sv.symbol.variable @sx <{hierarchical_name = "t.a.sub.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.symbol.modport @m <{name = "m", node_id = 10 : i64}> {
              talos.sv.symbol.modport_port @mx <{name = "x", node_id = 11 : i64, semantic_type = !i}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.a.x", referenced_symbol = @r::@t::@b::@a::@I::@ax, semantic_type = !i}> {}
              }
            }
            talos.sv.symbol.subroutine @get <{name = "get", node_id = 13 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
              talos.sv.statement.return <{node_id = 14 : i64}> {
                talos.sv.expression.hierarchical_value <{node_id = 15 : i64, referenced_path = "t.a.sub.x", referenced_symbol = @r::@t::@b::@a::@I::@sub::@S::@sx, semantic_type = !i}> {}
              }
            }
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "t.v", lifetime = 1 : i32, node_id = 20 : i64, semantic_type = !qv}> {}
        talos.sv.symbol.variable @p <{hierarchical_name = "t.p", lifetime = 1 : i32, node_id = 21 : i64, semantic_type = !vm}> {}
        talos.sv.symbol.variable @k <{hierarchical_name = "t.k", lifetime = 1 : i32, node_id = 22 : i64, semantic_type = !i}> {}
        talos.sv.symbol.variable @e <{hierarchical_name = "t.e", lifetime = 1 : i32, node_id = 23 : i64, semantic_type = !i}> {}

        talos.sv.symbol.subroutine @pick <{name = "pick", node_id = 24 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 25 : i64}> {
            talos.sv.expression.binary_op <{node_id = 26 : i64, operator_kind = 0 : i32, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "t.k", referenced_symbol = @r::@t::@b::@k, semantic_type = !i}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 28 : i64, semantic_type = !i}> {}
            }
          }
        }
        talos.sv.symbol.subroutine @two <{name = "two", node_id = 30 : i64, semantic_type = !fv, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 32 : i64}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "t.k", referenced_symbol = @r::@t::@b::@k, semantic_type = !i}> {}
              talos.sv.statement.return <{node_id = 34 : i64}> {
                talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !vi}> {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 37 : i64, semantic_type = !i}> {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 38 : i64}> {
              talos.sv.expression.element_select <{node_id = 39 : i64, semantic_type = !vi}> {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 41 : i64, semantic_type = !i}> {}
              }
            }
          }
        }
        talos.sv.symbol.subroutine @give <{name = "give", node_id = 45 : i64, semantic_type = !talos.subroutine<(!vi) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !vi}> {
              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.give.r", referenced_symbol = @r::@t::@b::@give::@gr, semantic_type = !vi}> {}
              talos.sv.expression.element_select <{node_id = 49 : i64, semantic_type = !vi}> {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 51 : i64, semantic_type = !i}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @gr <{direction = 1 : i32, hierarchical_name = "t.give.r", node_id = 52 : i64, semantic_type = !vi}> {}
        }
        talos.sv.symbol.subroutine @queue <{name = "queue", node_id = 53 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 54 : i64}> {
            talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "t.I.x", referenced_symbol = @r::@t::@b::@TI::@tx, semantic_type = !i}> attributes {member_name = "x"} {
              talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !vi}> {
                talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "pick", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 58 : i64, referenced_symbol = @r::@t::@b::@pick, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }
        talos.sv.symbol.subroutine @result <{name = "result", node_id = 60 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 61 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 62 : i64, referenced_path = "t.result.h", referenced_symbol = @r::@t::@b::@result::@rh}> {}
            talos.sv.statement.return <{node_id = 63 : i64}> {
              talos.sv.expression.member_access <{node_id = 64 : i64, referenced_path = "t.I.x", referenced_symbol = @r::@t::@b::@TI::@tx, semantic_type = !i}> attributes {member_name = "x"} {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "t.result.h", referenced_symbol = @r::@t::@b::@result::@rh, semantic_type = !vi}> {}
              }
            }
          }
          talos.sv.symbol.variable @rh <{node_id = 66 : i64, semantic_type = !vi}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "two", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 67 : i64, referenced_symbol = @r::@t::@b::@two, semantic_type = !vi, subroutine_kind = 0 : i32}> {}
          }
        }
        talos.sv.symbol.subroutine @out <{name = "out", node_id = 70 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 71 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 72 : i64, referenced_path = "t.out.h", referenced_symbol = @r::@t::@b::@out::@oh}> {}
            talos.sv.statement.expression_statement <{node_id = 73 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "give", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 74 : i64, referenced_symbol = @r::@t::@b::@give, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !vi}> {
                  talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "t.out.h", referenced_symbol = @r::@t::@b::@out::@oh, semantic_type = !vi}> {}
                  talos.sv.expression.empty_argument <{node_id = 77 : i64, semantic_type = !vi}> {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 78 : i64}> {
              talos.sv.expression.member_access <{node_id = 79 : i64, referenced_path = "t.I.x", referenced_symbol = @r::@t::@b::@TI::@tx, semantic_type = !i}> attributes {member_name = "x"} {
                talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "t.out.h", referenced_symbol = @r::@t::@b::@out::@oh, semantic_type = !vi}> {}
              }
            }
          }
          talos.sv.symbol.variable @oh <{node_id = 81 : i64, semantic_type = !vi}> {}
        }
        talos.sv.symbol.subroutine @port <{name = "port", node_id = 82 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 83 : i64}> {
            talos.sv.expression.member_access <{node_id = 84 : i64, referenced_path = "t.I.m.x", referenced_symbol = @r::@t::@b::@TI::@tm::@tmx, semantic_type = !i}> attributes {virtual_interface_modport = "m"} {
              talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "t.p", referenced_symbol = @r::@t::@b::@p, semantic_type = !vm}> {}
            }
          }
        }
        talos.sv.symbol.subroutine @inner <{name = "inner", node_id = 86 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 87 : i64}> {
            talos.sv.expression.member_access <{node_id = 88 : i64, referenced_path = "t.I.sub.x", referenced_symbol = @r::@t::@b::@TI::@tsub::@TS::@tsx, semantic_type = !i}> attributes {member_name = "x"} {
              talos.sv.expression.element_select <{node_id = 89 : i64, semantic_type = !vi}> {
                talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 91 : i64, semantic_type = !i}> {}
              }
            }
          }
        }
        talos.sv.symbol.subroutine @method <{name = "method", node_id = 92 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 93 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "get", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 94 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 95 : i64, semantic_type = !vi}> {
                talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 97 : i64, semantic_type = !i}> {}
              }
            }
          }
        }
        talos.sv.symbol.subroutine @known <{name = "known", node_id = 140 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 141 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 142 : i64, referenced_path = "t.known.h", referenced_symbol = @r::@t::@b::@known::@kh}> {}
            talos.sv.statement.return <{node_id = 143 : i64}> {
              talos.sv.expression.member_access <{node_id = 144 : i64, referenced_path = "t.I.x", referenced_symbol = @r::@t::@b::@TI::@tx, semantic_type = !i}> attributes {member_name = "x"} {
                talos.sv.expression.named_value <{node_id = 145 : i64, referenced_path = "t.known.h", referenced_symbol = @r::@t::@b::@known::@kh, semantic_type = !vi}> {}
              }
            }
          }
          talos.sv.symbol.variable @kh <{node_id = 146 : i64, semantic_type = !vi}> {
            talos.sv.expression.element_select <{node_id = 147 : i64, semantic_type = !vi}> {
              talos.sv.expression.named_value <{node_id = 148 : i64, referenced_path = "t.v", referenced_symbol = @r::@t::@b::@v, semantic_type = !qv}> {}
              talos.sv.expression.named_value <{node_id = 149 : i64, referenced_path = "t.k", referenced_symbol = @r::@t::@b::@k, semantic_type = !i}> {}
            }
          }
        }

        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 99 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 100 : i64}> {
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 101 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "queue", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 104 : i64, referenced_symbol = @r::@t::@b::@queue, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 105 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 106 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "result", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 108 : i64, referenced_symbol = @r::@t::@b::@result, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 109 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 110 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "out", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 112 : i64, referenced_symbol = @r::@t::@b::@out, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 113 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 114 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "port", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 116 : i64, referenced_symbol = @r::@t::@b::@port, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 117 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 118 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "inner", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 120 : i64, referenced_symbol = @r::@t::@b::@inner, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 121 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 122 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "method", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 124 : i64, referenced_symbol = @r::@t::@b::@method, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 125 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 126 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !i}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "known", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 128 : i64, referenced_symbol = @r::@t::@b::@known, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }

        talos.sv.symbol.instance_body @TI <{node_id = 150 : i64}> attributes {is_virtual_interface_type_instance = true, virtual_interface_identity = @r::@b::@a} {
          talos.sv.symbol.variable @tx <{name = "x", node_id = 151 : i64}> {}
          talos.sv.symbol.instance @tsub <{name = "sub", node_id = 152 : i64}> {
            talos.sv.symbol.instance_body @TS <{node_id = 153 : i64}> attributes {virtual_interface_identity = @r::@b::@I::@sub} {
              talos.sv.symbol.variable @tsx <{node_id = 154 : i64}> {}
            }
          }
          talos.sv.symbol.modport @tm <{node_id = 155 : i64}> {
            talos.sv.symbol.modport_port @tmx <{node_id = 156 : i64}> {
              talos.sv.expression.named_value <{node_id = 157 : i64, referenced_path = "t.I.x", referenced_symbol = @r::@t::@b::@TI::@tx, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.subroutine @tget <{name = "get", node_id = 158 : i64, semantic_type = !fi, subroutine_kind = 0 : i32}> {
            talos.sv.statement.return <{node_id = 159 : i64}> {
              talos.sv.expression.hierarchical_value <{node_id = 160 : i64, referenced_path = "t.I.sub.x", referenced_symbol = @r::@t::@b::@TI::@tsub::@TS::@tsx, semantic_type = !i}> {}
            }
          }
        }
      }
    }
  }
}
