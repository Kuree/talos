// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.10.2.2, 7.10.2.3: the index of a queue's insert and
// delete is an `input integer`. Validity is checked on the full four-state
// index before truncation to 32 bits; known values are truncated to 32 bits
// (10.7, 10.8) and sign-extended to the queue index.
//
// module top;
//   int q[$];
//   logic [64:0] big;
//   initial begin
//     q.insert(big, 9);
//     q.delete(big);
//   end
// endmodule

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> {
        }
        talos.sv.symbol.variable @s6.big <{hierarchical_name = "top.big", lifetime = 1 : i32, name = "big", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "insert", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.big", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.big, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "9", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.big", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.big, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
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
// CHECK: %[[INSERT:.*]] = simulation.packed.flatten %{{.*}} -> !simulation.logic<65>
// CHECK: %[[INSERT_BITS:.*]] = simulation.logic.to_bits %[[INSERT]] : !simulation.logic<65> -> i65
// CHECK: %[[INSERT_KNOWN:.*]] = simulation.logic.compare case_eq %[[INSERT]]
// CHECK: %[[INSERT_INT:.*]] = arith.trunci %[[INSERT_BITS]] : i65 to i32
// CHECK: %[[INSERT_WIDE:.*]] = arith.extsi %[[INSERT_INT]] : i32 to i64
// CHECK: %[[INSERT_INDEX:.*]] = arith.select %[[INSERT_KNOWN]], %[[INSERT_WIDE]], %{{.*}} : i64
// CHECK: simulation.queue.insert %{{.*}} into %{{.*}}[%[[INSERT_INDEX]]]
// CHECK: %[[DELETE:.*]] = simulation.packed.flatten %{{.*}} -> !simulation.logic<65>
// CHECK: %[[DELETE_BITS:.*]] = simulation.logic.to_bits %[[DELETE]] : !simulation.logic<65> -> i65
// CHECK: %[[DELETE_KNOWN:.*]] = simulation.logic.compare case_eq %[[DELETE]]
// CHECK: %[[DELETE_INT:.*]] = arith.trunci %[[DELETE_BITS]] : i65 to i32
// CHECK: %[[DELETE_WIDE:.*]] = arith.extsi %[[DELETE_INT]] : i32 to i64
// CHECK: %[[DELETE_INDEX:.*]] = arith.select %[[DELETE_KNOWN]], %[[DELETE_WIDE]], %{{.*}} : i64
// CHECK: simulation.queue.delete %{{.*}}[%[[DELETE_INDEX]]]
