// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A called function adds the queues a variable holds to an always_comb's
// sensitivity only when it reads into them (IEEE 1800-2023 9.2.2.2.1, 11.5.3).
// k reads only s.k: the block waits on s.k, with no queue watch. p changes q
// with push_back, so q is written in the function and is not in the
// sensitivity (9.2.2.2.1 b): the block has nothing to wait on.
//
//   module top;
//     typedef struct { int k; int d[$]; } s_t;
//     s_t s; int q[$]; int w, v;
//     function int k(); return s.k; endfunction
//     function int p(); q.push_back(1); return q.size(); endfunction
//     always_comb w = k();
//     always_comb v = p();
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!struct = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !queue}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s6.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 6 : i64, semantic_type = !struct}> {
        }
        talos.sv.symbol.variable @s7.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, semantic_type = !queue}> {
        }
        talos.sv.symbol.variable @s8.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 8 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s9.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 9 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s10.k <{default_lifetime = 1 : i32, hierarchical_name = "top.k", name = "k", node_id = 10 : i64, return_variable_path = "top.k.k", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s10.k::@s11.k, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.member_access <{node_id = 12 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16::@s17.k, semantic_type = !int}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "k", packed_offset = 0 : i64} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.s, semantic_type = !struct}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.variable @s11.k <{hierarchical_name = "top.k.k", is_compiler_generated, lifetime = 1 : i32, name = "k", node_id = 14 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s12.p <{default_lifetime = 1 : i32, hierarchical_name = "top.p", name = "p", node_id = 15 : i64, return_variable_path = "top.p.p", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.p::@s13.p, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 16 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "push_back", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.return <{node_id = 21 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 22 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s13.p <{hierarchical_name = "top.p.p", is_compiler_generated, lifetime = 1 : i32, name = "p", node_id = 24 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 25 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.w, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "k", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.k, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.v, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "p", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 34 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.p, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s16 <{hierarchical_name = "top", node_id = 35 : i64, semantic_type = !struct}> {
          talos.sv.symbol.field @s17.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 36 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.field @s18.d <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.d", name = "d", node_id = 37 : i64, semantic_type = !queue}> {
          }
        }
      }
    }
  }
}


// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[S:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_struct<
// CHECK-NOT: simulation.managed.watch
// CHECK: %[[K:[0-9]+]] = simulation.ref.subelement %[[S]]{{\[\[}}0]]
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.change %[[K]] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %{{arg[0-9]+}}: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK-NOT: simulation.managed.watch
// CHECK-NOT: simulation.suspend
// CHECK: simulation.ref.store
// CHECK-NEXT: simulation.return
// CHECK-NEXT: }
