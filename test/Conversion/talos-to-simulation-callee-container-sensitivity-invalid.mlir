// RUN: talos-opt %s --split-input-file --verify-diagnostics '--lower-talos-to-sim=opt-level=0'

// always_comb is sensitive to what a called function reads (IEEE 1800-2023
// 9.2.2.2.1), and the block watches each dynamic array a read variable holds,
// whose elements change in place. One held in a tagged union may be read only
// while it is the member the union holds (7.3, 11.9), and a variable with
// more dynamic arrays than the block can watch is refused, not missed.

//   typedef union tagged { int d []; int k; } u_t;
//   u_t v; int y;
//   function int g(); return v.d[0]; endfunction
//   always_comb y = g();

!int = !talos.integral<32, true, false, 31 : 0, int>
!dynarray = !talos.dynarray<!int>
!tagged = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "d", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !dynarray}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.unpacked_union_type @s40 <{hierarchical_name = "top", node_id = 40 : i64, semantic_type = !tagged}> {
          talos.sv.symbol.field @s41.d <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.d", name = "d", node_id = 41 : i64, semantic_type = !dynarray}> {
          }
          talos.sv.symbol.field @s42.k <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.k", name = "k", node_id = 42 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !tagged}> {
        }
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s9.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 9 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.g::@s10.g, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 13 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s40::@s41.d, semantic_type = !dynarray}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "d", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !tagged}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s10.g <{hierarchical_name = "top.g.g", is_compiler_generated, lifetime = 1 : i32, name = "g", node_id = 15 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 25 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              // expected-error@+1 {{a process with implicit sensitivity calls a function that may read a dynamic array held in a union; it cannot be watched}}
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// -----

//   int v [0:64][$]; int y;
//   function int g(); return v[1][0]; endfunction
//   always_comb y = g();

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!queues = !talos.ranged_unpacked_array<0 : 64 x !queue>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !queues}> {
        }
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s9.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 9 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.g::@s10.g, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !queues}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s10.g <{hierarchical_name = "top.g.g", is_compiler_generated, lifetime = 1 : i32, name = "g", node_id = 15 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 25 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              // expected-error@+1 {{a process with implicit sensitivity calls a function that may read more than 64 dynamic arrays held in one variable; they cannot all be watched}}
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}
