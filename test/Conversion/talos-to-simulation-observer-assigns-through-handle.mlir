// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2: an event expression whose function assigns to a member
// of an object reads the handle that selects the object, so a change of the
// handle evaluates it again. The values of an observer are its captures and
// then what it is evaluated again for. References to objects add nothing to the
// implicit sensitivity of always_comb (9.2.2.2.1).
//
//   module top;
//     class Box; int x; int d[]; endclass
//     Box p, handles[2]; int i, go;
//     function automatic int by_handle(); p.x = 1; return go; endfunction
//     function automatic int by_element(); handles[i].d = new[2]; return go; endfunction
//     function automatic void write(); p.x = go; endfunction
//     initial @(by_handle());
//     initial @(by_element());
//     always_comb write();
//   endmodule

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.observer.bind {{.*}} values(%arg1, %arg2, %arg1, %arg2, %
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.observer.bind {{.*}} values(%arg1, %arg2, %arg3, %arg1, %arg2, %arg3, %
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: %[[GO:arg1]]: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}
// CHECK: simulation.suspend.change %[[GO]] to

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.class_type @s5.Box <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Box", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Box", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Box>, this_variable_path = "top.Box::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.Box::@s32.this}> {
          talos.sv.symbol.class_property @s6.x <{hierarchical_name = "top.Box::x", name = "x", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.class_property @s7.d <{hierarchical_name = "top.Box::d", name = "d", node_id = 7 : i64, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> {}
          talos.sv.symbol.variable @s32.this <{hierarchical_name = "top.Box::this", is_compiler_generated, is_const, name = "this", node_id = 74 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Box>}> {}
        }
        talos.sv.symbol.variable @s20.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 28 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Box>}> {}
        talos.sv.symbol.variable @s21.handles <{hierarchical_name = "top.handles", lifetime = 1 : i32, name = "handles", node_id = 29 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.class_handle<@s1.$root::@s4.top::@s5.Box>>}> {}
        talos.sv.symbol.variable @s22.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s23.go <{hierarchical_name = "top.go", lifetime = 1 : i32, name = "go", node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s24.by_handle <{hierarchical_name = "top.by_handle", name = "by_handle", node_id = 32 : i64, return_variable_path = "top.by_handle.by_handle", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s24.by_handle::@s25.by_handle, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 33 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "top.Box::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Box::@s6.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "x"} {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.p, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Box>}> attributes {is_signed = false} {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.return <{node_id = 39 : i64}> {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.go", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.go, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s25.by_handle <{hierarchical_name = "top.by_handle.by_handle", is_compiler_generated, name = "by_handle", node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s26.by_element <{hierarchical_name = "top.by_element", name = "by_element", node_id = 42 : i64, return_variable_path = "top.by_element.by_element", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s26.by_element::@s27.by_element, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 43 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 46 : i64, referenced_path = "top.Box::d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Box::@s7.d, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false, member_name = "d"} {
                  talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Box>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.handles", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.handles, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.class_handle<@s1.$root::@s4.top::@s5.Box>>}> attributes {is_signed = false} {}
                    talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
                talos.sv.expression.new_array <{node_id = 50 : i64, semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>}> attributes {is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 52 : i64}> {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.go", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.go, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s27.by_element <{hierarchical_name = "top.by_element.by_element", is_compiler_generated, name = "by_element", node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s28.write <{hierarchical_name = "top.write", name = "write", node_id = 55 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 58 : i64, referenced_path = "top.Box::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Box::@s6.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "x"} {
                talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.p, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Box>}> attributes {is_signed = false} {}
              }
              talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.go", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.go, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @s29 <{hierarchical_name = "top", node_id = 61 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 62 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 63 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "by_handle", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 64 : i64, referenced_path = "top.by_handle", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s24.by_handle, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
            }
            talos.sv.statement.empty <{node_id = 65 : i64}> {}
          }
        }
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 66 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 67 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 68 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "by_element", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 69 : i64, referenced_path = "top.by_element", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s26.by_element, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
            }
            talos.sv.statement.empty <{node_id = 70 : i64}> {}
          }
        }
        talos.sv.symbol.procedural_block @s31 <{hierarchical_name = "top", node_id = 71 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "write", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 73 : i64, referenced_path = "top.write", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s28.write, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {}
          }
        }
      }
    }
  }
}

