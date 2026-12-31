// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

// IEEE 1800-2023 10.6, 13.5.2: passing a variable by ref in procedural assign
// or force does not read the variable when the callee only writes it; its
// dynamic index is still read. A callee that reads the ref formal still reads
// both the variable and its index.

// CHECK: assign {top.data, top.k}
// CHECK-NEXT: force {top.data, top.k}
// CHECK-NEXT: assign {top.da, top.k}

!int = !talos.integral<32, true, false, 31 : 0, int>
!arr2 = !talos.ranged_unpacked_array<0 : 1 x !int>

module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @k <{hierarchical_name = "top.k", lifetime = 1 : i32, name = "k", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @data <{hierarchical_name = "top.data", lifetime = 1 : i32, name = "data", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @f <{hierarchical_name = "top.f", lifetime = 1 : i32, name = "f", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @da <{hierarchical_name = "top.da", lifetime = 1 : i32, name = "da", node_id = 9 : i64, semantic_type = !arr2}> {}

        talos.sv.symbol.subroutine @store <{default_lifetime = 0 : i32, hierarchical_name = "top.store", name = "store", node_id = 10 : i64, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @dst <{direction = 3 : i32, hierarchical_name = "top.store.dst", lifetime = 0 : i32, name = "dst", node_id = 11 : i64, semantic_type = !int}> {}
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.store.dst", referenced_symbol = @root::@top::@body::@store::@dst, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.data", referenced_symbol = @root::@top::@body::@data, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.return <{node_id = 17 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 18 : i64, semantic_type = !int}> {}
            }
          }
        }

        talos.sv.symbol.subroutine @load <{default_lifetime = 0 : i32, hierarchical_name = "top.load", name = "load", node_id = 20 : i64, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @src <{direction = 3 : i32, hierarchical_name = "top.load.src", lifetime = 0 : i32, name = "src", node_id = 21 : i64, semantic_type = !int}> {}
          talos.sv.statement.return <{node_id = 22 : i64}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.load.src", referenced_symbol = @root::@top::@body::@load::@src, semantic_type = !int}> {}
          }
        }

        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.procedural_assign <{is_force = false, node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "store", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 35 : i64, referenced_path = "top.store", referenced_symbol = @root::@top::@body::@store, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.element_select <{node_id = 36 : i64, semantic_type = !int}> {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.da", referenced_symbol = @root::@top::@body::@da, semantic_type = !arr2}> {}
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.k", referenced_symbol = @root::@top::@body::@k, semantic_type = !int}> {}
                  }
                }
              }
            }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 40 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.f", referenced_symbol = @root::@top::@body::@f, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "store", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 43 : i64, referenced_path = "top.store", referenced_symbol = @root::@top::@body::@store, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !int}> {
                    talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.da", referenced_symbol = @root::@top::@body::@da, semantic_type = !arr2}> {}
                    talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.k", referenced_symbol = @root::@top::@body::@k, semantic_type = !int}> {}
                  }
                }
              }
            }
            talos.sv.statement.procedural_assign <{is_force = false, node_id = 50 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.r", referenced_symbol = @root::@top::@body::@r, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "load", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 53 : i64, referenced_path = "top.load", referenced_symbol = @root::@top::@body::@load, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.element_select <{node_id = 54 : i64, semantic_type = !int}> {
                    talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.da", referenced_symbol = @root::@top::@body::@da, semantic_type = !arr2}> {}
                    talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.k", referenced_symbol = @root::@top::@body::@k, semantic_type = !int}> {}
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
