// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' --emit-bytecode -o /dev/null

// IEEE 1800-2017 20.12: the levels operand is evaluated at execution time.
// Preparation resolves the possible hierarchy targets and lowering compares
// the live value against their relative depths before applying control.
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.levels <{hierarchical_name = "top.levels", lifetime = 1 : i32, name = "levels", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.statement_block @s6.target <{block_kind = 0 : i32, hierarchical_name = "top.target", name = "target", node_id = 6 : i64}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.block <{block_path = "top.target", block_symbol = @s1.$root::@s3.top::@s4.top::@s6.target, node_id = 10 : i64}> {
                talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = false, is_final = false, node_id = 11 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  }
                  talos.sv.statement.empty <{node_id = 13 : i64}> {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$assertoff", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.levels", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.levels, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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

// CHECK: %[[ZERO:.*]] = arith.constant 0 : i64
// CHECK: %[[LEVELS32:.*]] = simulation.ref.load {{.*}} : !simulation.ref<i32> -> i32
// CHECK: %[[LEVELS:.*]] = arith.extsi %[[LEVELS32]] : i32 to i64
// CHECK: %[[ALL:.*]] = arith.cmpi eq, %[[LEVELS]], %[[ZERO]] : i64
// CHECK: %[[INCLUDED:.*]] = arith.cmpi ugt, %[[LEVELS]], %[[ZERO]] : i64
// CHECK: %[[SELECTED:.*]] = arith.ori %[[ALL]], %[[INCLUDED]] : i1
// CHECK: cf.cond_br %[[SELECTED]]
// CHECK: simulation.assert.control {{.*}} action <off> assertion
