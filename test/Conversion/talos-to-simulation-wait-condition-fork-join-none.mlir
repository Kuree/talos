// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2: the operands of a wait condition are what its evaluation
// reads. The function starts a process with fork ... join_none that reads c and
// d: these are no operands, and the process, which writes c, does not make the
// condition be evaluated again. The fork reads k for its own declaration (9.3.2),
// before the process starts.
//
//   module top;
//     int v, k, c, d;
//     function bit f(int y);
//       fork
//         automatic int i = k;
//         begin
//           automatic int j = d;
//           c = c + i + j;
//         end
//       join_none
//       return y > 1;
//     endfunction
//     initial wait (f(v));
//   endmodule

// The condition has four captures, v, k, c and d, and watches the first two.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[V:arg[0-9]+]]: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %[[K:arg[0-9]+]]: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %[[C:arg[0-9]+]]: {{[^,]+}}, simulation.descriptor_id = 2 : i64}, %[[D:arg[0-9]+]]: {{[^,]+}}, simulation.descriptor_id = 3 : i64}
// CHECK-NOT: simulation.observer.reads_begin
// CHECK: simulation.observer.bind @{{.+}} values(%[[V]], %[[K]], %[[C]], %[[D]], %[[V]], %[[K]] : {{.+}}, !simulation.ref<i32>) captures 4

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s6.k <{hierarchical_name = "top.k", lifetime = 1 : i32, name = "k", node_id = 6 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s7.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s8.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 8 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s9.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 9 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s11.f, semantic_type = !talos.subroutine<(!int) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 10 : i64}> {
            talos.sv.statement.block <{block_kind = 3 : i32, block_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s12, node_id = 11 : i64}> {
              talos.sv.statement.list <{node_id = 12 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 13 : i64, referenced_path = "top.f.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s12::@s13.i}> {
                }
                talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s12::@s14, node_id = 14 : i64}> {
                  talos.sv.statement.list <{node_id = 15 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 16 : i64, referenced_path = "top.f.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s12::@s14::@s15.j}> {
                    }
                    talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.c, semantic_type = !int}> attributes {is_signed = true} {
                        }
                        talos.sv.expression.binary_op <{node_id = 20 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                          talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.c, semantic_type = !int}> attributes {is_signed = true} {
                            }
                            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.f.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s12::@s13.i, semantic_type = !int}> attributes {is_signed = true} {
                            }
                          }
                          talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.f.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s12::@s14::@s15.j, semantic_type = !int}> attributes {is_signed = true} {
                          }
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.return <{node_id = 25 : i64}> {
              talos.sv.expression.binary_op <{node_id = 26 : i64, operator_kind = 14 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.f.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f::@s10.y, semantic_type = !int}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.y <{direction = 0 : i32, hierarchical_name = "top.f.y", lifetime = 1 : i32, name = "y", node_id = 29 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.variable @s11.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 30 : i64, semantic_type = !bit}> {
          }
          talos.sv.symbol.statement_block @s12 <{block_kind = 3 : i32, hierarchical_name = "top.f", node_id = 31 : i64}> {
            talos.sv.symbol.variable @s13.i <{hierarchical_name = "top.f.i", name = "i", node_id = 32 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.k, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.symbol.statement_block @s14 <{block_kind = 0 : i32, hierarchical_name = "top.f", node_id = 34 : i64}> {
              talos.sv.symbol.variable @s15.j <{hierarchical_name = "top.f.j", name = "j", node_id = 35 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 37 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 38 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 39 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.f, semantic_type = !bit, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.empty <{node_id = 41 : i64}> {
            }
          }
        }
      }
    }
  }
}

