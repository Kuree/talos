// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s --check-prefix=PREPARE
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1 makes always_comb sensitive to what a called
// function reads, except (b) what the block or the function also writes,
// compared by longest static prefix (11.5.3). By 9.2.2.2 no other process
// writes those parts, but other parts of the same variable stay inputs.
//
//   module top;
//     logic [3:0] m [0:3];
//     logic [3:0] w, a, y, i, hv;
//     function void f(); m[1] = m[2]; endfunction
//     function void f2(); f(); top.hv[i] = a; endfunction
//     function void g(); w <= a; endfunction
//     always_comb f2();
//     always_comb begin g(); y = w; end
//   endmodule

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!memory = !talos.ranged_unpacked_array<0 : 3 x !nibble>
!index = !talos.integral<32, true, false, 31 : 0, int>
!void = !talos.void

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 5 : i64, semantic_type = !memory}> {
        }
        talos.sv.symbol.variable @s6.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 6 : i64, semantic_type = !nibble}> {
        }
        talos.sv.symbol.variable @s7.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, semantic_type = !nibble}> {
        }
        talos.sv.symbol.variable @s8.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 8 : i64, semantic_type = !nibble}> {
        }
        talos.sv.symbol.variable @s40.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 40 : i64, semantic_type = !nibble}> {
        }
        talos.sv.symbol.variable @s41.hv <{hierarchical_name = "top.hv", lifetime = 1 : i32, name = "hv", node_id = 41 : i64, semantic_type = !nibble}> {
        }
        // m[1] = m[2]
        talos.sv.symbol.subroutine @s9.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.m, semantic_type = !memory}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !index}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.m, semantic_type = !memory}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !index}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        // f(); top.hv[i] = a
        talos.sv.symbol.subroutine @s42.f2 <{default_lifetime = 1 : i32, hierarchical_name = "top.f2", name = "f2", node_id = 42 : i64, semantic_type = !talos.subroutine<() -> !void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 44 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f, semantic_type = !void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            }
          }
          talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !logic}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !logic}> attributes {is_signed = false} {
                talos.sv.expression.hierarchical_value <{node_id = 48 : i64, referenced_path = "top.hv", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s41.hv, semantic_type = !nibble}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s40.i, semantic_type = !nibble}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !nibble}> attributes {is_signed = false} {
              }
            }
          }
        }
        // w <= a
        talos.sv.symbol.subroutine @s18.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 20 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.w, semantic_type = !nibble}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !nibble}> attributes {is_signed = false} {
              }
            }
          }
        }
        // always_comb f2();
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f2", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "top.f2", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.f2, semantic_type = !void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            }
          }
        }
        // always_comb begin g(); y = w; end
        talos.sv.symbol.procedural_block @s26 <{hierarchical_name = "top", node_id = 26 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 27 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18.g, semantic_type = !void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.y, semantic_type = !nibble}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.w, semantic_type = !nibble}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}



// f writes a part of m; f2 does so too, through f, and writes a part of hv
// through a hierarchical name and a dynamic index. g writes all of w.
// PREPARE: callee_name = "f"{{.*}}simulation.callee_formals = [], simulation.callee_part_written_captures = ["top.m"], simulation.callee_read_captures = ["top.m"], simulation.callee_written_captures = ["top.m"]
// PREPARE: callee_name = "f2"{{.*}}simulation.callee_formals = [], simulation.callee_part_written_captures = ["top.hv", "top.m"], simulation.callee_read_captures = ["top.a", "top.i", "top.m"], simulation.callee_read_windows = {top.m = array<i64: 8, 4>}, simulation.callee_written_captures = ["top.hv", "top.m"]
// PREPARE: callee_name = "g"{{.*}}simulation.callee_formals = [], simulation.callee_nonblocking_written_captures = ["top.w"], simulation.callee_read_captures = ["top.a"], simulation.callee_whole_written_captures = ["top.w"], simulation.callee_written_captures = ["top.w"]

// always_comb f2() watches i, a, and m[2], which f reads, without waking on the
// store f makes to m[1].
// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[M:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<0 : 3 x {{.*}}, %[[A:arg[0-9]+]]: {{[^{]*}}{simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %[[I:arg[0-9]+]]: {{[^{]*}}{simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
// CHECK: %[[M2:[0-9]+]] = simulation.ref.subelement %[[M]]{{\[\[}}2]]
// CHECK: simulation.suspend.any %[[I]], %[[A]], %[[M2]] edges [0, 0, 0] to ^bb{{[0-9]+}} <{site = #schedule.continuation<id = {{[0-9]+}}>}> {schedule.procedural_event_wait}

// The other block reads w itself, but g writes all of w: it watches only a.
// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %{{arg[0-9]+}}: {{[^{]*}}{simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %[[A2:arg[0-9]+]]: {{[^{]*}}{simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}
// CHECK: simulation.suspend.change %[[A2]] to ^bb{{[0-9]+}} <{site = #schedule.continuation<id = {{[0-9]+}}>}> : !simulation.ref
