// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Runtime behavior is checked in ../Runtime/talos-to-simulation-std-randomize-initializer.test.

// REQUIRES: z3

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @result <{hierarchical_name = "top.result", lifetime = 1 : i32, name = "result", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@instance::@body}> attributes {is_signed = true} {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
                talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.x", referenced_symbol = @root::@instance::@body::@x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.x", referenced_symbol = @root::@instance::@body::@x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.empty_argument <{node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@instance::@body}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "init %0d %0d", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<95 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
              }
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.result", referenced_symbol = @root::@instance::@body::@result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.x", referenced_symbol = @root::@instance::@body::@x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// IEEE 1800-2017 10.5 and 18.12: static initialization precedes every
// process, so std::randomize must fall back to the initialization stream.
// CHECK: simulation.code_unit.decl {{[0-9]+}} in 1 function hierarchy "top.result.$static_initializer"
// CHECK-LABEL: simulation.func @__talos_root
// CHECK: simulation.call
// CHECK: simulation.spawn
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: simulation.random.state
// CHECK: simulation.random.set_state
