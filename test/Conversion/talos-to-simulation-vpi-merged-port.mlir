// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

//   function void outer;
//     input s;
//     output o;
//     reg [7:0] o;
//     if (s) o = 8'd32;
//   endfunction
//   function automatic void own;
//     input s;
//     output o;
//     reg [7:0] o;
//     o = s;
//   endfunction
//   task t;
//     input s;
//     output o;
//     reg [7:0] o;
//     o = s;
//   endtask
//   reg [7:0] b;
//   initial begin outer(1, b); own(1, b); t(1, b); end
// The output o and the declaration of its data type are one variable, which VPI
// lists once, for a static and for an automatic subroutine (IEEE 1800-2023
// 13.3).

// CHECK: simulation.storage.decl [[S:[0-9]+]] {{.*}} hierarchy "top.outer.s"
// CHECK: simulation.storage.decl [[O:[0-9]+]] {{.*}} hierarchy "top.outer.o"
// CHECK: simulation.vpi_static_local.bind [[S]] in [[OUTER:[0-9]+]] ordinal 0
// CHECK: simulation.vpi_static_local.bind [[O]] in [[OUTER]] ordinal 1
// CHECK-NOT: simulation.vpi_static_local.bind
// CHECK: simulation.vpi_local.decl {{.*}} hierarchy "top.own.s"
// CHECK: simulation.vpi_local.decl {{.*}} hierarchy "top.own.o"
// CHECK-NOT: simulation.vpi_local.decl
// CHECK: simulation.vpi_static_local.bind {{[0-9]+}} in [[TASK:[0-9]+]] ordinal 0
// CHECK: simulation.vpi_static_local.bind {{[0-9]+}} in [[TASK]] ordinal 1
// CHECK-NOT: simulation.vpi_static_local.bind
// CHECK-NOT: simulation.vpi_local.decl

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.subroutine @s5.outer <{default_lifetime = 1 : i32, hierarchical_name = "top.outer", name = "outer", node_id = 5 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, true, 0 : 0, logic>, !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 7 : i64, referenced_path = "top.outer.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.outer::@s8.o}> {}
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 8 : i64}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.outer.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.outer::@s6.s, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.outer.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.outer::@s7.o, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {folded_constant = "8'd32", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "8'd32", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.s <{direction = 0 : i32, hierarchical_name = "top.outer.s", lifetime = 1 : i32, name = "s", node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.formal_argument @s7.o <{direction = 1 : i32, hierarchical_name = "top.outer.o", lifetime = 1 : i32, merged_variable_path = "top.outer.o", merged_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.outer::@s8.o, name = "o", node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
          talos.sv.symbol.variable @s8.o <{hierarchical_name = "top.outer.o", lifetime = 1 : i32, name = "o", node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
        }
        talos.sv.symbol.subroutine @s9.own <{hierarchical_name = "top.own", name = "own", node_id = 18 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, true, 0 : 0, logic>, !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 20 : i64, referenced_path = "top.own.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.own::@s12.o}> {}
            talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.own.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.own::@s11.o, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.own.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.own::@s10.s, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.s <{direction = 0 : i32, hierarchical_name = "top.own.s", name = "s", node_id = 26 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.formal_argument @s11.o <{direction = 1 : i32, hierarchical_name = "top.own.o", merged_variable_path = "top.own.o", merged_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.own::@s12.o, name = "o", node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
          talos.sv.symbol.variable @s12.o <{hierarchical_name = "top.own.o", name = "o", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
        }
        talos.sv.symbol.subroutine @s13.t <{default_lifetime = 1 : i32, hierarchical_name = "top.t", name = "t", node_id = 29 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, true, 0 : 0, logic>, !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 30 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 31 : i64, referenced_path = "top.t.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.t::@s16.o}> {}
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.t.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.t::@s15.o, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                talos.sv.expression.conversion <{node_id = 35 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.t.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.t::@s14.s, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s14.s <{direction = 0 : i32, hierarchical_name = "top.t.s", lifetime = 1 : i32, name = "s", node_id = 37 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.formal_argument @s15.o <{direction = 1 : i32, hierarchical_name = "top.t.o", lifetime = 1 : i32, merged_variable_path = "top.t.o", merged_variable_symbol = @s1.$root::@s3.top::@s4.top::@s13.t::@s16.o, name = "o", node_id = 38 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
          talos.sv.symbol.variable @s16.o <{hierarchical_name = "top.t.o", lifetime = 1 : i32, name = "o", node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
        }
        talos.sv.symbol.variable @s17.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 40 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {}
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 41 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 42 : i64}> {
            talos.sv.statement.list <{node_id = 43 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "outer", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 45 : i64, referenced_path = "top.outer", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.outer, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 46 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 47 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 51 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "own", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 53 : i64, referenced_path = "top.own", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.own, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 54 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 55 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 56 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 59 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 60 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 61 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 62 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 63 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 64 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 65 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 67 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {}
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

