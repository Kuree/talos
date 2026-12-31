// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 10.6: an event expression, a wait condition
// and the value of a procedural continuous assignment change with what they
// read. A whole dynamic array read, here by a method or as an argument by
// value, reads its elements, which change in place without a change of the
// handle the variable holds: each watches the array, not only the variable,
// and watches it once when it reads it twice. A task reaches the module's
// array through its context and watches it too.
//
//   module top;
//     int q[$]; int d[]; int y, n1, n2, n3;
//     function automatic int g(int r[$]); return r[1]; endfunction
//     task automatic tk; wait (d.sum() == 4) n3++; endtask
//     always @(q.sum()) n1++;
//     initial wait (q.size() == g(q)) n2++;
//     initial assign y = d.size() + d.sum();
//     initial tk();
//   endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[TD:.+]] = simulation.context.storage %arg0[1] : !simulation.ref<!simulation.dynamic_array<i32>>
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%[[TD]], %[[TD]], %[[W0:[0-9]+]] : {{.*}}, !simulation.managed_watch) captures
// CHECK: %[[D0:.+]] = simulation.ref.load %[[TD]] : !simulation.ref<!simulation.dynamic_array<i32>>
// CHECK-NEXT: %[[W0]] = simulation.managed.watch container_size %[[D0]]

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: ^bb5(%{{.+}}: i32):
// CHECK-NEXT: %[[Q1:.+]] = simulation.ref.load %arg1 : !simulation.ref<!simulation.queue<i32, 0>>
// CHECK-NEXT: %[[W1:.+]] = simulation.managed.watch container_size %[[Q1]]
// CHECK-NEXT: %[[O1:.+]] = simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %[[W1]] :
// CHECK-NEXT: simulation.suspend.observe %[[O1]],

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %[[W2:[0-9]+]] : {{.*}}, !simulation.managed_watch) captures
// CHECK: %[[Q2:.+]] = simulation.ref.load %arg1 : !simulation.ref<!simulation.queue<i32, 0>>
// CHECK-NEXT: %[[W2]] = simulation.managed.watch container_size %[[Q2]]

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.observer.reads_begin %arg0
// CHECK: %[[D:.+]] = simulation.ref.load %arg1 : !simulation.ref<!simulation.dynamic_array<i32>>
// CHECK-NEXT: %[[W3:.+]] = simulation.managed.watch container_size %[[D]]
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[W3]]
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.spawn @top.$override.46(%arg0, %arg2, %arg1)
// CHECK-LABEL: simulation.func private @top.$override.46(
// CHECK-SAME: schedule.prime_on_spawn
// CHECK: cf.br ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[WAIT]]:
// CHECK: %[[READS:[0-9]+]] = simulation.managed.watch.null
// CHECK-NEXT: simulation.suspend.any %arg2, %[[READS]] edges [0, 0]

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {
        }
        talos.sv.symbol.variable @s6.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, semantic_type = !talos.dynarray<!int>}> {
        }
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s8.n1 <{hierarchical_name = "top.n1", lifetime = 1 : i32, name = "n1", node_id = 8 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s9.n2 <{hierarchical_name = "top.n2", lifetime = 1 : i32, name = "n2", node_id = 9 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s10.n3 <{hierarchical_name = "top.n3", lifetime = 1 : i32, name = "n3", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s11.g <{hierarchical_name = "top.g", name = "g", node_id = 11 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s11.g::@s13.g, semantic_type = !talos.subroutine<(!queue) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.g.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.g::@s12.r, semantic_type = !queue}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s12.r <{direction = 0 : i32, hierarchical_name = "top.g.r", name = "r", node_id = 16 : i64, semantic_type = !queue}> {
          }
          talos.sv.symbol.variable @s13.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 17 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s14.tk <{hierarchical_name = "top.tk", name = "tk", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 19 : i64}> {
            talos.sv.expression.binary_op <{node_id = 20 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 21 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.dynarray<!int>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
              talos.sv.expression.unary_op <{node_id = 25 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.n3", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.n3, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 27 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 28 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 29 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.unary_op <{node_id = 33 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.n1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.n1, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 35 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 36 : i64}> {
            talos.sv.expression.binary_op <{node_id = 37 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 38 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
              talos.sv.expression.unary_op <{node_id = 43 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.n2", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.n2, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 45 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.procedural_assign <{is_force = false, node_id = 46 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.binary_op <{node_id = 49 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 50 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.dynarray<!int>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 52 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.dynarray<!int>}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 54 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "tk", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 56 : i64, referenced_path = "top.tk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.tk, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

