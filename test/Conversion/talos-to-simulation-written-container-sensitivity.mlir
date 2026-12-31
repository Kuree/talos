// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1(b): always_comb is not sensitive to what it also
// writes. A queue the block changes with a method is written whole, so the
// block does not watch it: the first block runs once. A block that stores
// r[0] still watches r[1] for a change of its value. In an array of
// queues, only the queue the block changes leaves the sensitivity.
//
//   module top;
//     int q[$]; int r[$]; int qa[2][$]; int x, y, z;
//     always_comb begin q.push_back(1); x = q.size(); end
//     always_comb begin r[0] = 5; y = r[1]; end
//     always_comb begin qa[1].push_back(1); z = qa[1].size() + qa[0].size(); end
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!queues = !talos.ranged_unpacked_array<0 : 1 x !queue>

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
        talos.sv.symbol.variable @s6.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 6 : i64, semantic_type = !queue}> {
        }
        talos.sv.symbol.variable @s7.qa <{hierarchical_name = "top.qa", lifetime = 1 : i32, name = "qa", node_id = 7 : i64, semantic_type = !queues}> {
        }
        talos.sv.symbol.variable @s8.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 8 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s9.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 9 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s10.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 12 : i64}> {
            talos.sv.statement.list <{node_id = 13 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "push_back", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.x, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 21 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 24 : i64}> {
            talos.sv.statement.list <{node_id = 25 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !queue}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 30 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.y, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !queue}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 38 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 39 : i64}> {
            talos.sv.statement.list <{node_id = 40 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "push_back", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 42 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.qa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.qa, semantic_type = !queues}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 45 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 47 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.z, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.binary_op <{node_id = 50 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 51 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      talos.sv.expression.element_select <{node_id = 52 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.qa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.qa, semantic_type = !queues}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 54 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        }
                      }
                    }
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 55 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.qa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.qa, semantic_type = !queues}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !int}> attributes {is_signed = true} {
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
  }
}


// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %{{arg[0-9]+}}: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK-NOT: simulation.managed.watch
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
// CHECK-NEXT: }

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[R:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} : i32
// CHECK-NEXT: %[[RLOADED:[0-9]+]] = simulation.ref.load %[[R]]
// CHECK-NEXT: %[[INDEX:[a-z0-9_]+]] = arith.constant {{.*}}1 : i64
// CHECK-NEXT: %[[BASE:[0-9]+]] = simulation.container.read %[[RLOADED]], %[[INDEX]]
// CHECK: %[[OBS:[0-9]+]] = simulation.observer.bind {{.*}} values(%[[R]], %[[R]] :
// CHECK: simulation.suspend.observe %{{[0-9]+}}, %[[OBS]], %{{[^,]+}}, %[[BASE]] conditions

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[QA:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.queue<i32, 0>>>
// CHECK: %[[FIRST:[0-9]+]] = simulation.ref.subelement %[[QA]]{{\[\[}}0{{\]\]}}
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} : i32
// CHECK-NEXT: %[[LOADED:[0-9]+]] = simulation.ref.load %[[FIRST]]
// CHECK-NEXT: %[[WATCH:[0-9]+]] = simulation.managed.watch container_size %[[LOADED]]
// CHECK-NEXT: simulation.suspend.any %[[FIRST]], %[[WATCH]] edges [0, 0] to
