// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The implicit event list of an always @* adds the variables its statement
// reads, also those a fork branch in it reads (IEEE 1800-2023 9.4.2.2). The
// branch is lowered as a function of its own; what it reads is named again
// in the process, which waits on x instead of waiting forever.
//
//   module top; int x, y; always @* fork y = x + 1; join
//     initial begin #1 x = 3; #1 $display("%0d", y); end endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[X:arg1]]: !simulation.ref<i32>
// CHECK-NOT: simulation.suspend.forever
// CHECK: simulation.suspend.change %[[X]] to ^bb2
// CHECK: simulation.spawn @unit_0.fork.10.0.0(%arg0, %[[X]], %arg2)
// CHECK-NEXT: simulation.suspend.join all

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
        talos.sv.symbol.variable @s5.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 5 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 6 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 9 : i64}> {
            }
            talos.sv.statement.block <{block_kind = 1 : i32, node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !int}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 17 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 18 : i64}> {
            talos.sv.statement.list <{node_id = 19 : i64}> {
              talos.sv.statement.timed <{node_id = 20 : i64}> {
                talos.sv.timing.delay <{node_id = 21 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !int}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 27 : i64}> {
                talos.sv.timing.delay <{node_id = 28 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 31 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {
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

