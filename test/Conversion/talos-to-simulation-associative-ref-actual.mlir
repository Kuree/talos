// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   int counts[int];
//   function automatic void read(ref int value); endfunction
//   initial read(counts[5]);
//
// IEEE 1800-2023 7.8.7: an associative array entry that does not exist is
// allocated when it is the actual of an argument passed by reference, whether
// the subroutine writes the argument or not.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[PATH:.*]] = simulation.reference_path.assoc %arg0, %[[COUNTS:.*]][%{{.*}}] watching
// CHECK: %[[EXISTS:.*]] = simulation.assoc.exists %[[COUNTS]]
// CHECK: cf.cond_br %[[EXISTS]], ^[[CALL:bb[0-9]+]], ^[[ALLOCATE:bb[0-9]+]]
// CHECK: ^[[CALL]]:
// CHECK: %[[ACTUAL:.*]] = simulation.argument_ref.from_path %[[PATH]]
// CHECK: simulation.call @unit_0(%arg0, %[[ACTUAL]])
// CHECK: ^[[ALLOCATE]]:
// CHECK: %[[READ:.*]] = simulation.assoc.read %[[COUNTS]]
// CHECK: cf.br ^[[STORE:bb[0-9]+]](%[[READ]] : i32)
// CHECK: ^[[STORE]](%[[VALUE:.*]]: i32):
// CHECK: %[[ENTRY:.*]] = simulation.argument_ref.from_path %[[PATH]]
// CHECK: simulation.argument_ref.store %[[VALUE]] to %[[ENTRY]]
// CHECK: cf.br ^[[CALL]]

!int = !talos.integral<32, true, false, 31 : 0, int>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.counts <{hierarchical_name = "top.counts", lifetime = 1 : i32, name = "counts", node_id = 5 : i64, semantic_type = !talos.assoc<!int, !int, false>}> {
        }
        talos.sv.symbol.subroutine @s6.read <{hierarchical_name = "top.read", name = "read", node_id = 6 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
          }
          talos.sv.symbol.formal_argument @s7.value <{direction = 3 : i32, hierarchical_name = "top.read.value", name = "value", node_id = 8 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "read", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 11 : i64, referenced_path = "top.read", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.read, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.counts", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.counts, semantic_type = !talos.assoc<!int, !int, false>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}
