// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.3: a wait depends on everything that the evaluation of its
// condition reads, here the variable l1, which only the constraint of the class
// reads, whether a function in the condition calls randomize() or the condition
// itself. The call is a method call of an object, which adds nothing to the
// sensitivity of an always_comb (9.2.2.2.1).
//
//   module t;
//     int l1 = 0;
//     int y, z;
//     class A;
//       rand int x;
//       constraint c { x == l1; }
//     endclass
//     A a = new;
//     function automatic int f();
//       void'(a.randomize());
//       return 5;
//     endfunction
//     initial begin wait (f() == 5); y = 1; end
//     initial wait (a.randomize() == 1) y = 2;
//     always_comb z = f();
//   endmodule

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %arg1: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}
// CHECK: simulation.suspend.observe {{%.+}}, {{%.+}}, %arg1, %arg3 conditions 0 {{.*}} {schedule.condition_wait, simulation.reports_managed_reads}
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %arg1: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}
// CHECK: simulation.suspend.observe {{%.+}}, {{%.+}}, %arg1, %arg3 conditions 0 {{.*}} {schedule.condition_wait}
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.call @unit_2(
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
// CHECK-NOT: simulation.suspend
// CHECK: simulation.func private @observer_

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!A = !talos.class_handle<@s1.$root::@s4.t::@s8.A>

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.l1 <{hierarchical_name = "t.l1", lifetime = 1 : i32, name = "l1", node_id = 5 : i64, semantic_type = !int}> {
          talos.sv.expression.integer_literal <{constant_value = "0", node_id = 6 : i64, semantic_type = !int}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "t.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s7.z <{hierarchical_name = "t.z", lifetime = 1 : i32, name = "z", node_id = 8 : i64, semantic_type = !int}> {
        }
        talos.sv.type.class_type @s8.A <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "t.A", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "A", node_id = 9 : i64, semantic_type = !A, this_variable_path = "t.A::this", this_variable_symbol = @s1.$root::@s3.t::@s4.t::@s8.A::@s30.this}> {
          talos.sv.symbol.class_property @s9.x <{hierarchical_name = "t.A::x", name = "x", node_id = 10 : i64, rand_mode = 1 : i32, semantic_type = !int}> {
          }
          talos.sv.symbol.constraint_block @s10.c <{hierarchical_name = "t.A::c", name = "c", node_id = 11 : i64, this_variable_path = "t.A::c.this", this_variable_symbol = @s1.$root::@s3.t::@s4.t::@s8.A::@s10.c::@s11.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 12 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 13 : i64}> {
                talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "t.A::x", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s8.A::@s9.x, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "t.l1", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.l1, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.symbol.variable @s11.this <{hierarchical_name = "t.A::c.this", is_compiler_generated, is_const, name = "this", node_id = 17 : i64, semantic_type = !A}> {
            }
          }
          talos.sv.symbol.subroutine @s12.randomize <{hierarchical_name = "t.A::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 19 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s13.pre_randomize <{hierarchical_name = "t.A::pre_randomize", is_builtin, name = "pre_randomize", node_id = 20 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 21 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s14.post_randomize <{hierarchical_name = "t.A::post_randomize", is_builtin, name = "post_randomize", node_id = 22 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 23 : i64}> {
            }
          }
          talos.sv.symbol.variable @s30.this <{hierarchical_name = "t.A::this", is_compiler_generated, is_const, name = "this", node_id = 75 : i64, semantic_type = !A}> {
          }
        }
        talos.sv.symbol.variable @s24.a <{hierarchical_name = "t.a", lifetime = 1 : i32, name = "a", node_id = 38 : i64, semantic_type = !A}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 39 : i64, semantic_type = !A}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.subroutine @s25.f <{hierarchical_name = "t.f", name = "f", node_id = 40 : i64, return_variable_path = "t.f.f", return_variable_symbol = @s1.$root::@s3.t::@s4.t::@s25.f::@s26.f, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 41 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, is_void_casted, node_id = 43 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "t.f", system_scope_symbol = @s1.$root::@s3.t::@s4.t::@s25.f}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.a", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s24.a, semantic_type = !A}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.return <{node_id = 45 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "5", node_id = 46 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s26.f <{hierarchical_name = "t.f.f", is_compiler_generated, name = "f", node_id = 47 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s27 <{hierarchical_name = "t", node_id = 48 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 49 : i64}> {
            talos.sv.statement.list <{node_id = 50 : i64}> {
              talos.sv.statement.wait <{node_id = 51 : i64}> {
                talos.sv.expression.binary_op <{node_id = 52 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 53 : i64, referenced_path = "t.f", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s25.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", node_id = 54 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.empty <{node_id = 55 : i64}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "t.y", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 59 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s28 <{hierarchical_name = "t", node_id = 60 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 61 : i64}> {
            talos.sv.expression.binary_op <{node_id = 62 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 63 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "t", system_scope_symbol = @s1.$root::@s3.t::@s4.t}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.a", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s24.a, semantic_type = !A}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 65 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 66 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 67 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "t.y", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", node_id = 69 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s29 <{hierarchical_name = "t", node_id = 70 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "t.z", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.z, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 74 : i64, referenced_path = "t.f", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s25.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}
