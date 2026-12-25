// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.8.1: an index of a wildcard type is unsigned. The box of a
// signed one has no signed flag, and so the descriptor and ID of any other
// container of the same lowered storage type.

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!wild = !talos.assoc<!talos.untyped, !talos.string, true>

module {
  talos.sv.symbol.definition @top_def <{
      definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
      node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 2 : i64,
        referenced_path = "top", referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top",
          name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @values <{hierarchical_name = "top.values",
            lifetime = 1 : i32, name = "values", node_id = 4 : i64,
            semantic_type = !queue}> {}
        talos.sv.symbol.variable @items <{hierarchical_name = "top.items",
            lifetime = 1 : i32, name = "items", node_id = 5 : i64,
            semantic_type = !wild}> {}
        talos.sv.symbol.statement_block @block <{
            block_kind = 0 : i32, hierarchical_name = "top", node_id = 6 : i64
        }> {
          talos.sv.symbol.variable @key <{hierarchical_name = "top.key",
              lifetime = 1 : i32, name = "key", node_id = 7 : i64,
              semantic_type = !int}> {}
        }
        talos.sv.symbol.procedural_block @initial <{
            hierarchical_name = "top", node_id = 8 : i64,
            procedure_kind = 0 : i32}> {
          talos.sv.statement.block <{node_id = 9 : i64}> {
            talos.sv.statement.list <{node_id = 10 : i64}> {
              talos.sv.statement.variable_declaration <{
                  node_id = 11 : i64, referenced_path = "top.key",
                  referenced_symbol = @root::@top::@body::@block::@key}> {}
              talos.sv.statement.expression_statement <{
                  node_id = 12 : i64}> {
                talos.sv.expression.call <{
                  argument_count = 2 : i64, callee_name = "push_back",
                  constraint_restrictions = [],
                  defaulted_arguments = array<i64: 0, 0>,
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false, has_this_class = false, is_super_class = false,
                  is_system_call = true, node_id = 13 : i64,
                  semantic_type = !talos.void, subroutine_kind = 0 : i32,
                  system_library_cell = "work.top", system_scope_path = "top",
                  system_scope_symbol = @root::@top::@body::@block
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 14 : i64,
                    referenced_path = "top.values",
                    referenced_symbol = @root::@top::@body::@values,
                    semantic_type = !queue
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.named_value <{
                    node_id = 15 : i64,
                    referenced_path = "top.key",
                    referenced_symbol = @root::@top::@body::@block::@key,
                    semantic_type = !int
                  }> attributes {
                    is_signed = true
                  } {}
                }
              }
              talos.sv.statement.expression_statement <{
                  node_id = 16 : i64}> {
                talos.sv.expression.assignment <{
                  assignment_kind = 0 : i32,
                  node_id = 17 : i64, semantic_type = !talos.string
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.element_select <{
                    node_id = 18 : i64,
                    semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {
                    talos.sv.expression.named_value <{
                      node_id = 19 : i64,
                      referenced_path = "top.items",
                      referenced_symbol = @root::@top::@body::@items,
                      semantic_type = !wild
                    }> attributes {
                      is_signed = false
                    } {}
                    talos.sv.expression.named_value <{
                      node_id = 20 : i64,
                      referenced_path = "top.key",
                      referenced_symbol = @root::@top::@body::@block::@key,
                      semantic_type = !int
                    }> attributes {
                      is_signed = true
                    } {}
                  }
                  talos.sv.expression.string_literal <{
                    constant_value = "x",
                    node_id = 21 : i64, semantic_type = !talos.string
                  }> attributes {
                    is_signed = false
                  } {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-NOT: element_flags<signed>
// CHECK: simulation.container.create {{.*}}bit_width = 32 : i64{{.*}}element_flags = #simulation.element_flags<none>{{.*}}type_id = [[PLAIN:[0-9]+]] : i64
// CHECK-NOT: element_flags<signed>
// CHECK: simulation.container.create {{.*}}bit_width = 32 : i64{{.*}}container_kind = #simulation.container_kind<dynamic_array>, element_flags = #simulation.element_flags<none>{{.*}}type_id = [[PLAIN]] : i64
// CHECK-NOT: element_flags<signed>
// CHECK: simulation.box.pack
