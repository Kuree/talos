// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s --check-prefix=WAIT

// A procedural continuous assignment follows the variable that it reads through
// a virtual interface. Without a path to the handle it waits for that variable
// in every instance: then the root is empty, or the step after a container is a
// unit attribute (IEEE 1800-2023 4.9.2, 10.6, 25.5.4, 25.9).
//   function int queue();  return v[pick()].x; endfunction
//   function int result(); virtual I h = two(); return h.x; endfunction
//   function int out();    virtual I h; give(h); return h.x; endfunction
//   function int port();   return p.x; endfunction           // virtual I.m p
//   function int inner();  return v[0].sub.x; endfunction    // nested interface
//   function int method(); return v[0].get(); endfunction    // returns sub.x
//   function int known();  virtual I h = v[k]; return h.x; endfunction
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "top.v", {{[^>]*>[^>]*>}}, unit, "@s3.$root::@s6.top::@s7.a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "", {{[^>]*>[^>]*>}}, "@s3.$root::@s6.top::@s7.a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "", {{[^>]*>[^>]*>}}, "@s3.$root::@s6.top::@s7.a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "top.p", {{[^>]*>[^>]*>}}, "@s3.$root::@s6.top::@s7.a\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "", {{[^>]*>[^>]*>}}, "@s3.$root::@s6.top::@s8.I::@s10.sub\0Ax"]]
// CHECK: talos.sv.statement.procedural_assign
// CHECK: inferred_wait = [{{.*}}root = "top.a.sub.x"
// CHECK: talos.sv.statement.procedural_assign
// CHECK: callee_read_captures = {{\[\[}}#simulation.wait_name<root = "top.v", {{[^>]*>[^>]*>}}, [{{[0-9]+}}], "@s3.$root::@s6.top::@s7.a\0Ax"]]

// WAIT: simulation.func private @top.$override.115(
// WAIT: %[[X:.*]] = simulation.context.storage %arg0[0] : !simulation.ref<i32>
// WAIT: cf.br ^[[LOOP:bb[0-9]+]](%[[X]] :
// WAIT: ^[[LOOP]](%[[SAME:.*]]: !simulation.ref<i32>):
// WAIT: simulation.suspend.any %arg2, %arg3, %[[SAME]],

!int = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.subroutine<() -> !int, false>
!t2 = !talos.virtual_interface<@s3.$root::@s6.top::@s7.a, "">
!t3 = !talos.queue<!t2, 0>
!t4 = !talos.virtual_interface<@s3.$root::@s6.top::@s7.a, "m">
!t5 = !talos.subroutine<() -> !t2, false>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.Sub <{definition_kind = 1 : i32, hierarchical_name = "Sub", name = "Sub", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s7.a <{hierarchical_name = "top.a", is_uninstantiated = false, name = "a", node_id = 7 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s8.I <{hierarchical_name = "top.a", name = "I", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s7.a} {
            talos.sv.symbol.variable @s9.x <{hierarchical_name = "top.a.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !int}> {}
            talos.sv.symbol.instance @s10.sub <{hierarchical_name = "top.a.sub", is_uninstantiated = false, name = "sub", node_id = 10 : i64, referenced_path = "Sub", referenced_symbol = @s1.Sub}> {
              talos.sv.symbol.instance_body @s11.Sub <{hierarchical_name = "top.a.sub", name = "Sub", node_id = 11 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s8.I::@s10.sub} {
                talos.sv.symbol.variable @s12.x <{hierarchical_name = "top.a.sub.x", lifetime = 1 : i32, name = "x", node_id = 12 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.symbol.modport @s13.m <{hierarchical_name = "top.a.m", name = "m", node_id = 13 : i64}> {
              talos.sv.symbol.modport_port @s14.x <{hierarchical_name = "top.a.m.x", name = "x", node_id = 14 : i64, semantic_type = !int}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.a::@s8.I::@s9.x, semantic_type = !int}> {}
              }
            }
            talos.sv.symbol.subroutine @s15.get <{hierarchical_name = "top.a.get", name = "get", node_id = 16 : i64, return_variable_path = "top.a.get.get", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s7.a::@s8.I::@s15.get::@s16.get, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.return <{node_id = 17 : i64}> {
                talos.sv.expression.hierarchical_value <{node_id = 18 : i64, referenced_path = "top.a.sub.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.a::@s8.I::@s10.sub::@s11.Sub::@s12.x, semantic_type = !int}> {}
              }
              talos.sv.symbol.variable @s16.get <{hierarchical_name = "top.a.get.get", is_compiler_generated, name = "get", node_id = 19 : i64, semantic_type = !int}> {}
            }
          }
        }
        talos.sv.symbol.variable @s17.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 20 : i64, semantic_type = !t3}> {}
        talos.sv.symbol.variable @s18.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 21 : i64, semantic_type = !t4}> {}
        talos.sv.symbol.variable @s19.k <{hierarchical_name = "top.k", lifetime = 1 : i32, name = "k", node_id = 22 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s20.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 23 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s21.pick <{hierarchical_name = "top.pick", name = "pick", node_id = 24 : i64, return_variable_path = "top.pick.pick", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s21.pick::@s22.pick, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 25 : i64}> {
            talos.sv.expression.binary_op <{node_id = 26 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.k", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s19.k, semantic_type = !int}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 28 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.symbol.variable @s22.pick <{hierarchical_name = "top.pick.pick", is_compiler_generated, name = "pick", node_id = 29 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s23.two <{hierarchical_name = "top.two", name = "two", node_id = 30 : i64, return_variable_path = "top.two.two", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s23.two::@s24.two, semantic_type = !t5, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 32 : i64}> {
              talos.sv.expression.binary_op <{node_id = 33 : i64, operator_kind = 9 : i32, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.k", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s19.k, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 35 : i64, semantic_type = !int}> {}
              }
              talos.sv.statement.return <{node_id = 36 : i64}> {
                talos.sv.expression.element_select <{node_id = 37 : i64, semantic_type = !t2}> {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 39 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 40 : i64}> {
              talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !t2}> {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 43 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.variable @s24.two <{hierarchical_name = "top.two.two", is_compiler_generated, name = "two", node_id = 44 : i64, semantic_type = !t2}> {}
        }
        talos.sv.symbol.subroutine @s25.give <{hierarchical_name = "top.give", name = "give", node_id = 45 : i64, semantic_type = !talos.subroutine<(!t2) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !t2}> {
              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.give.r", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s25.give::@s26.r, semantic_type = !t2}> {}
              talos.sv.expression.element_select <{node_id = 49 : i64, semantic_type = !t2}> {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 51 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s26.r <{direction = 1 : i32, hierarchical_name = "top.give.r", name = "r", node_id = 52 : i64, semantic_type = !t2}> {}
        }
        talos.sv.symbol.subroutine @s27.queue <{hierarchical_name = "top.queue", name = "queue", node_id = 53 : i64, return_variable_path = "top.queue.queue", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s27.queue::@s28.queue, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 54 : i64}> {
            talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "top.I.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s46.x, semantic_type = !int}> attributes {member_name = "x", member_spelling = "v[pick()].x"} {
              talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !t2}> {
                talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "pick", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 58 : i64, referenced_path = "top.pick", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s21.pick, semantic_type = !int, subroutine_kind = 0 : i32}> {}
              }
            }
          }
          talos.sv.symbol.variable @s28.queue <{hierarchical_name = "top.queue.queue", is_compiler_generated, name = "queue", node_id = 59 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s29.result <{hierarchical_name = "top.result", name = "result", node_id = 60 : i64, return_variable_path = "top.result.result", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s29.result::@s30.result, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 61 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 62 : i64, referenced_path = "top.result.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s29.result::@s31.h}> {}
            talos.sv.statement.return <{node_id = 63 : i64}> {
              talos.sv.expression.member_access <{node_id = 64 : i64, referenced_path = "top.I.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s46.x, semantic_type = !int}> attributes {member_name = "x", member_spelling = "h.x"} {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.result.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s29.result::@s31.h, semantic_type = !t2}> {}
              }
            }
          }
          talos.sv.symbol.variable @s30.result <{hierarchical_name = "top.result.result", is_compiler_generated, name = "result", node_id = 66 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s31.h <{hierarchical_name = "top.result.h", name = "h", node_id = 67 : i64, semantic_type = !t2}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "two", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 68 : i64, referenced_path = "top.two", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s23.two, semantic_type = !t2, subroutine_kind = 0 : i32}> {}
          }
        }
        talos.sv.symbol.subroutine @s32.out <{hierarchical_name = "top.out", name = "out", node_id = 69 : i64, return_variable_path = "top.out.out", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s32.out::@s33.out, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 70 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 71 : i64, referenced_path = "top.out.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s32.out::@s34.h}> {}
            talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "give", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 73 : i64, referenced_path = "top.give", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s25.give, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 74 : i64, semantic_type = !t2}> {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.out.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s32.out::@s34.h, semantic_type = !t2}> {}
                  talos.sv.expression.empty_argument <{node_id = 76 : i64, semantic_type = !t2}> {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 77 : i64}> {
              talos.sv.expression.member_access <{node_id = 78 : i64, referenced_path = "top.I.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s46.x, semantic_type = !int}> attributes {member_name = "x", member_spelling = "h.x"} {
                talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.out.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s32.out::@s34.h, semantic_type = !t2}> {}
              }
            }
          }
          talos.sv.symbol.variable @s33.out <{hierarchical_name = "top.out.out", is_compiler_generated, name = "out", node_id = 80 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s34.h <{hierarchical_name = "top.out.h", name = "h", node_id = 81 : i64, semantic_type = !t2}> {}
        }
        talos.sv.symbol.subroutine @s35.port <{hierarchical_name = "top.port", name = "port", node_id = 82 : i64, return_variable_path = "top.port.port", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s35.port::@s36.port, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 83 : i64}> {
            talos.sv.expression.member_access <{node_id = 84 : i64, referenced_path = "top.I.m.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s50.m::@s51.x, semantic_type = !int}> attributes {member_name = "x", member_spelling = "p.x", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "m"} {
              talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.p", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s18.p, semantic_type = !t4}> {}
            }
          }
          talos.sv.symbol.variable @s36.port <{hierarchical_name = "top.port.port", is_compiler_generated, name = "port", node_id = 86 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s37.inner <{hierarchical_name = "top.inner", name = "inner", node_id = 87 : i64, return_variable_path = "top.inner.inner", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s37.inner::@s38.inner, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 88 : i64}> {
            talos.sv.expression.member_access <{node_id = 89 : i64, referenced_path = "top.I.sub.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s47.sub::@s48.Sub::@s49.x, semantic_type = !int}> attributes {member_name = "x", member_spelling = "v[0].sub.x"} {
              talos.sv.expression.element_select <{node_id = 90 : i64, semantic_type = !t2}> {
                talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 92 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.variable @s38.inner <{hierarchical_name = "top.inner.inner", is_compiler_generated, name = "inner", node_id = 93 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s39.method <{hierarchical_name = "top.method", name = "method", node_id = 94 : i64, return_variable_path = "top.method.method", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s39.method::@s40.method, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 95 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "get", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 96 : i64, referenced_path = "top.I.get", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s52.get, semantic_type = !int, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 97 : i64, semantic_type = !t2}> {
                talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 99 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.variable @s40.method <{hierarchical_name = "top.method.method", is_compiler_generated, name = "method", node_id = 100 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s41.known <{hierarchical_name = "top.known", name = "known", node_id = 101 : i64, return_variable_path = "top.known.known", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s41.known::@s42.known, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 102 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 103 : i64, referenced_path = "top.known.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s41.known::@s43.h}> {}
            talos.sv.statement.return <{node_id = 104 : i64}> {
              talos.sv.expression.member_access <{node_id = 105 : i64, referenced_path = "top.I.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s46.x, semantic_type = !int}> attributes {member_name = "x", member_spelling = "h.x"} {
                talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.known.h", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s41.known::@s43.h, semantic_type = !t2}> {}
              }
            }
          }
          talos.sv.symbol.variable @s42.known <{hierarchical_name = "top.known.known", is_compiler_generated, name = "known", node_id = 107 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s43.h <{hierarchical_name = "top.known.h", name = "h", node_id = 108 : i64, semantic_type = !t2}> {
            talos.sv.expression.element_select <{node_id = 109 : i64, semantic_type = !t2}> {
              talos.sv.expression.named_value <{node_id = 110 : i64, referenced_path = "top.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s17.v, semantic_type = !t3}> {}
              talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "top.k", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s19.k, semantic_type = !int}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @s44 <{hierarchical_name = "top", node_id = 112 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 113 : i64}> {
            talos.sv.statement.list <{node_id = 114 : i64}> {
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 115 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 116 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "queue", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 118 : i64, referenced_path = "top.queue", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s27.queue, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 119 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 120 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "result", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 122 : i64, referenced_path = "top.result", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s29.result, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 123 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 124 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "out", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 126 : i64, referenced_path = "top.out", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s32.out, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 127 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 128 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "port", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 130 : i64, referenced_path = "top.port", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s35.port, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 131 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 132 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 133 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "inner", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 134 : i64, referenced_path = "top.inner", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s37.inner, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 135 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 136 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "method", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 138 : i64, referenced_path = "top.method", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s39.method, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
              talos.sv.statement.procedural_assign <{is_force = true, node_id = 139 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 140 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.e", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s20.e, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "known", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 142 : i64, referenced_path = "top.known", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s41.known, semantic_type = !int, subroutine_kind = 0 : i32}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s45.I <{hierarchical_name = "top.I", name = "I", node_id = 143 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s7.a} {
          talos.sv.symbol.variable @s46.x <{hierarchical_name = "top.I.x", lifetime = 1 : i32, name = "x", node_id = 144 : i64, semantic_type = !int}> {}
          talos.sv.symbol.instance @s47.sub <{hierarchical_name = "top.I.sub", is_uninstantiated = false, name = "sub", node_id = 145 : i64, referenced_path = "Sub", referenced_symbol = @s1.Sub}> {
            talos.sv.symbol.instance_body @s48.Sub <{hierarchical_name = "top.I.sub", name = "Sub", node_id = 146 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s8.I::@s10.sub} {
              talos.sv.symbol.variable @s49.x <{hierarchical_name = "top.I.sub.x", lifetime = 1 : i32, name = "x", node_id = 147 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.symbol.modport @s50.m <{hierarchical_name = "top.I.m", name = "m", node_id = 148 : i64}> {
            talos.sv.symbol.modport_port @s51.x <{hierarchical_name = "top.I.m.x", name = "x", node_id = 149 : i64, semantic_type = !int}> attributes {direction = 0 : i32} {
              talos.sv.expression.named_value <{node_id = 150 : i64, referenced_path = "top.I.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s46.x, semantic_type = !int}> {}
            }
          }
          talos.sv.symbol.subroutine @s52.get <{hierarchical_name = "top.I.get", name = "get", node_id = 151 : i64, return_variable_path = "top.I.get.get", return_variable_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s52.get::@s53.get, semantic_type = !t1, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 152 : i64}> {
              talos.sv.expression.hierarchical_value <{node_id = 153 : i64, referenced_path = "top.I.sub.x", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s45.I::@s47.sub::@s48.Sub::@s49.x, semantic_type = !int}> {}
            }
            talos.sv.symbol.variable @s53.get <{hierarchical_name = "top.I.get.get", is_compiler_generated, name = "get", node_id = 154 : i64, semantic_type = !int}> {}
          }
        }
      }
    }
  }
}
