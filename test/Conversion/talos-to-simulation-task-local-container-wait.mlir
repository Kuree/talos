// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.3: a wait on a whole read of an automatic variable of a
// task, which a process it forks changes in place, watches the elements of the
// queue it holds. A variable declared in an always_comb is not watched: the
// block itself writes it (9.2.2.2.1).
//
//   module top;
//     int n, y;
//     task automatic tk;
//       int l[$] = '{1, 2};
//       fork l[0] = 40; join_none
//       wait (l.sum() == 42) n = 1;
//     endtask
//     initial tk();
//     always_comb begin int c[$]; c.push_back(n); y = c.sum(); end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[L:[0-9]+]] = simulation.ref.alloc %{{.+}} : !simulation.queue<i32, 0>
// CHECK: simulation.observer.bind @{{.+}} values(%[[L]], %[[L]], %[[W:[0-9]+]] :
// CHECK: %[[LOAD:[0-9]+]] = simulation.ref.load %[[L]]
// CHECK-NEXT: %[[W]] = simulation.managed.watch container_size %[[LOAD]]

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.change %arg1 to {{.+}} : !simulation.ref<i32>{{$}}
// CHECK-NEXT: }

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
        talos.sv.symbol.variable @s5.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 5 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 6 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s7.tk <{hierarchical_name = "top.tk", name = "tk", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 9 : i64, referenced_path = "top.tk.l", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.tk::@s8.l}> {
            }
            talos.sv.statement.block <{block_kind = 3 : i32, node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.tk.l", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.tk::@s8.l, semantic_type = !queue}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "40", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.statement.wait <{node_id = 17 : i64}> {
              talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.tk.l", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.tk::@s8.l, semantic_type = !queue}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "42", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.n, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @s8.l <{hierarchical_name = "top.tk.l", name = "l", node_id = 26 : i64, semantic_type = !queue}> {
            talos.sv.expression.simple_assignment_pattern <{node_id = 27 : i64, semantic_type = !queue}> attributes {is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "tk", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 32 : i64, referenced_path = "top.tk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.tk, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.statement_block @s10 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 33 : i64}> {
          talos.sv.symbol.variable @s11.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 34 : i64, semantic_type = !queue}> {
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 35 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s10, node_id = 36 : i64}> {
            talos.sv.statement.list <{node_id = 37 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 38 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10::@s11.c}> {
              }
              talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "push_back", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 40 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10::@s11.c, semantic_type = !queue}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.n, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 46 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10::@s11.c, semantic_type = !queue}> attributes {is_signed = false} {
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
}

