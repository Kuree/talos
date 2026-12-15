// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A queue element passed by const ref is read through the queue: the
// always_comb and the always @* wait on the queue variable and on its
// contents (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2). Storing an empty queue where
// the variable holds none, to give the reference an owner, is no write of the
// variable, so it does not take the queue out of the always_comb list.
//
//   module top; int q[$] = '{0, 0}; int y, z;
//     function automatic int f(const ref int v); return v + 1; endfunction
//     always_comb y = f(q[0]); always @* z = f(q[0]);
//     initial ...
//   endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[Q:arg1]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: simulation.reference_path.index
// CHECK: simulation.call @unit_1(
// CHECK: %[[LOAD:.+]] = simulation.ref.load %[[Q]]
// CHECK-NEXT: %[[WATCH:.+]] = simulation.managed.watch container_size %[[LOAD]]
// CHECK-NEXT: simulation.suspend.any %[[Q]], %[[WATCH]] edges [0, 0] to ^bb1

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[Q:arg1]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: %[[LOAD:.+]] = simulation.ref.load %[[Q]]
// CHECK-NEXT: %[[WATCH:.+]] = simulation.managed.watch container_size %[[LOAD]]
// CHECK-NEXT: simulation.suspend.any %[[Q]], %[[WATCH]] edges [0, 0]
// CHECK: simulation.reference_path.index
// CHECK: simulation.call @unit_1(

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
          talos.sv.expression.simple_assignment_pattern <{node_id = 6 : i64, semantic_type = !queue}> attributes {is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 7 : i64, semantic_type = !int}> attributes {is_signed = true} {
            }
            talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 9 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s7.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s8.f <{hierarchical_name = "top.f", name = "f", node_id = 11 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s10.f, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.f.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s9.v, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s9.v <{direction = 3 : i32, hierarchical_name = "top.f.v", is_const, name = "v", node_id = 16 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.variable @s10.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 17 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 22 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 26 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 27 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 28 : i64}> {
            }
            talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.z, semantic_type = !int}> attributes {is_signed = true} {
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 32 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 36 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 37 : i64}> {
            talos.sv.statement.list <{node_id = 38 : i64}> {
              talos.sv.statement.timed <{node_id = 39 : i64}> {
                talos.sv.timing.delay <{node_id = 40 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 47 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 48 : i64}> {
                talos.sv.timing.delay <{node_id = 49 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 50 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
                  talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 52 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%0d %0d", node_id = 53 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.z, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 58 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 60 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 62 : i64}> {
                talos.sv.timing.delay <{node_id = 63 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 64 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 65 : i64}> {
                  talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 66 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%0d %0d", node_id = 67 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.z, semantic_type = !int}> attributes {is_signed = true} {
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

