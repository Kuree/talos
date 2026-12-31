// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=PREPARE
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// An always_comb watches the elements that the functions it calls name with
// constant subscripts (IEEE 1800-2023 9.2.2.2.1, 11.5.3), also by a string key
// or in a structure. What a function reads of a const ref argument, it reads of
// the actual (13.5.2).
//
//   module top;
//     typedef struct { int n; int q[$]; } item;
//     int m[string];
//     item s;
//     int y, z;
//     function automatic int f(); return m["a"]; endfunction
//     function automatic int g(const ref item r); return r.q[1]; endfunction
//     function automatic int h(); return g(s); endfunction
//     always_comb y = f() + g(s);
//     always_comb z = h();
//   endmodule

// PREPARE: always_comb {top.m["a"], top.s<64+64>[1]}
// PREPARE-NEXT: always_comb {top.s<64+64>[1]}

// Both arrays use element watches, including the one with a string index.
// CHECK-NOT: changed_argument
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[Q:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}1]]
// CHECK-DAG: simulation.managed.watch element %{{.*}} element [1, 0, 32, 97]
// CHECK-DAG: simulation.managed.watch element %[[Q]] element [1, 0, 32]
// CHECK: simulation.suspend.any

// The runtime can compare the packed element that the second block reads.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: %[[QUEUE:.*]] = simulation.ref.subelement %arg1{{\[\[}}1]]
// CHECK: %[[WATCH:.*]] = simulation.managed.watch element %[[QUEUE]] element [1, 0, 32]
// CHECK: simulation.suspend.any %[[WATCH]], %[[QUEUE]] edges

!int = !talos.integral<32, true, false, 31 : 0, int>
!assoc = !talos.assoc<!talos.string, !int, false>
!item = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "n", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "q", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.queue<!int, 0>}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.item <{hierarchical_name = "top.item", name = "item", node_id = 5 : i64, semantic_type = !item}> {
        }
        talos.sv.symbol.variable @s6.m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 6 : i64, semantic_type = !assoc}> {
        }
        talos.sv.symbol.variable @s7.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 7 : i64, semantic_type = !item}> {
        }
        talos.sv.symbol.variable @s8.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 8 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s9.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 9 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s10.f <{hierarchical_name = "top.f", name = "f", node_id = 10 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s10.f::@s11.f, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.m, semantic_type = !assoc}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.string}> attributes {is_implicit = true, is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "a", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s11.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 16 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s12.g <{hierarchical_name = "top.g", name = "g", node_id = 17 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s14.g, semantic_type = !talos.subroutine<(!item) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 18 : i64}> {
            talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19::@s21.q, semantic_type = !talos.queue<!int, 0>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "q", packed_offset = 32 : i64} {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.g.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g::@s13.r, semantic_type = !item}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s13.r <{direction = 3 : i32, hierarchical_name = "top.g.r", is_const, name = "r", node_id = 23 : i64, semantic_type = !item}> {
          }
          talos.sv.symbol.variable @s14.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 24 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s15.h <{hierarchical_name = "top.h", name = "h", node_id = 25 : i64, return_variable_path = "top.h.h", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s15.h::@s16.h, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 26 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 27 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !item}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.variable @s16.h <{hierarchical_name = "top.h.h", is_compiler_generated, name = "h", node_id = 29 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.binary_op <{node_id = 34 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 35 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 36 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !item}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 38 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.z, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "h", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 42 : i64, referenced_path = "top.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s19 <{hierarchical_name = "top", node_id = 43 : i64, semantic_type = !item}> {
          talos.sv.symbol.field @s20.n <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.n", name = "n", node_id = 44 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.field @s21.q <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.q", name = "q", node_id = 45 : i64, semantic_type = !talos.queue<!int, 0>}> {
          }
        }
      }
    }
  }
}
