// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 21.6: the user string of $value$plusargs is a plusarg prefix
// followed by a conversion, and uppercase, lowercase, and leading `0` forms of
// that conversion are all valid.  `%0d` therefore names the same decimal
// conversion `%d` does, over the same `N=` prefix.

module {
  talos.sv.symbol.definition @s0.t <{
    definition_kind = 0 : i32, hierarchical_name = "t", name = "t",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.t <{
      hierarchical_name = "t", is_uninstantiated = false, name = "t",
      node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t
    }> {
      talos.sv.symbol.instance_body @s4.t <{
        hierarchical_name = "t", name = "t", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.v <{
          hierarchical_name = "t.v", lifetime = 1 : i32, name = "v",
          node_id = 5 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
        }
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "t", node_id = 6 : i64, procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.conditional <{
              check_kind = 0 : i32, condition_count = 1 : i64,
              condition_pattern_flags = array<i64: 0>, has_else = false,
              node_id = 8 : i64
            }> {
              talos.sv.expression.call <{
                argument_count = 2 : i64, callee_name = "$value$plusargs",
                constraint_restrictions = [],
                defaulted_arguments = array<i64: 0, 0>,
                has_inline_constraints = false,
                has_iterator_expression = false, has_output_arguments = true,
                has_this_class = false,
                is_super_class = false, is_system_call = true,
                node_id = 9 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>,
                subroutine_kind = 0 : i32, system_library_cell = "work.t",
                system_scope_path = "t",
                system_scope_symbol = @s1.$root::@s3.t::@s4.t
              }> attributes {
                is_signed = true
              } {
                talos.sv.expression.string_literal <{
                  constant_value = "N=%0d",
                  node_id = 10 : i64,
                  semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> attributes {
                  is_signed = false
                } {
                }
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 11 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> attributes {
                  is_signed = true
                } {
                  talos.sv.expression.named_value <{
                    node_id = 12 : i64,
                    referenced_path = "t.v",
                    referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.v,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                  talos.sv.expression.empty_argument <{
                    node_id = 13 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                }
              }
              talos.sv.statement.expression_statement <{
                node_id = 14 : i64
              }> {
                talos.sv.expression.call <{
                  argument_count = 2 : i64, callee_name = "$display",
                  constraint_restrictions = [],
                  defaulted_arguments = array<i64: 0, 0>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = false, is_super_class = false,
                  is_system_call = true, node_id = 15 : i64,
                  semantic_type = !talos.void, subroutine_kind = 1 : i32,
                  system_library_cell = "work.t", system_scope_path = "t",
                  system_scope_symbol = @s1.$root::@s3.t::@s4.t
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.string_literal <{
                    constant_value = "%0d",
                    node_id = 16 : i64,
                    semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                  }> attributes {
                    is_signed = false
                  } {
                  }
                  talos.sv.expression.named_value <{
                    node_id = 17 : i64,
                    referenced_path = "t.v",
                    referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.v,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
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

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[PREFIX:.*]] = simulation.string.literal "N="
// CHECK: %[[TAIL:.*]], %[[FOUND:.*]] = simulation.plusarg.value %{{.*}}, %[[PREFIX]]
// CHECK: simulation.plusarg.parse_logic %[[TAIL]] <{radix = #simulation.radix<decimal>}> : (!simulation.string) -> !simulation.logic<32>
