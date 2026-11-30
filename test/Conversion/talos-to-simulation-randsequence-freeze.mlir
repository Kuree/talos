// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// IEEE 1800-2017 18.17 gives a randsequence an automatic grammar scope.
// Production declarations remain symbols in that scope, while preparation
// freezes a non-symbol production graph into the isolated executable unit.

module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.statement_block @s5 <{block_kind = 0 : i32, hierarchical_name = "m", node_id = 5 : i64}> {
          talos.sv.symbol.rand_seq_production @s6.main <{hierarchical_name = "m.main", name = "main", node_id = 6 : i64, semantic_type = !talos.void}> attributes {argument_count = 0 : i64, rule_blocks = [@s1.$root::@s3.m::@s4.m::@s5::@s6.main::@s7], rule_count = 1 : i64, rule_has_rand_join_expressions = array<i64: 0>, rule_has_weight_code_blocks = array<i64: 0>, rule_has_weights = array<i64: 0>, rule_is_rand_join = array<i64: 0>, rule_item_counts = array<i64: 1>} {
            talos.sv.symbol.statement_block @s7 <{block_kind = 0 : i32, hierarchical_name = "m.main", node_id = 7 : i64}> {
            }
            talos.sv.rand_seq.item <{node_id = 8 : i64}> attributes {argument_count = 0 : i64, has_target = true, target = @s1.$root::@s3.m::@s4.m::@s5::@s8.leaf, target_path = "m.leaf"} {
            }
          }
          talos.sv.symbol.rand_seq_production @s8.leaf <{hierarchical_name = "m.leaf", name = "leaf", node_id = 9 : i64, semantic_type = !talos.void}> attributes {argument_count = 1 : i64, rule_blocks = [@s1.$root::@s3.m::@s4.m::@s5::@s8.leaf::@s10], rule_count = 1 : i64, rule_has_rand_join_expressions = array<i64: 0>, rule_has_weight_code_blocks = array<i64: 0>, rule_has_weights = array<i64: 0>, rule_is_rand_join = array<i64: 0>, rule_item_counts = array<i64: 1>} {
            talos.sv.symbol.formal_argument @s9.value <{direction = 0 : i32, hierarchical_name = "m.leaf.value", name = "value", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.symbol.statement_block @s10 <{block_kind = 0 : i32, hierarchical_name = "m.leaf", node_id = 12 : i64}> {
            }
            talos.sv.rand_seq.code_block <{node_id = 13 : i64}> attributes {block = @s1.$root::@s3.m::@s4.m::@s5::@s8.leaf::@s10, block_path = "m.leaf"} {
              talos.sv.statement.block <{node_id = 14 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "m.leaf.value", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5::@s8.leaf::@s9.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "m", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.rand_sequence <{node_id = 16 : i64}> attributes {first_production = @s1.$root::@s3.m::@s4.m::@s5::@s6.main, first_production_path = "m.main", has_first_production = true, production_count = 2 : i64} {
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK-SAME: #simulation.local_binding<path = "m.leaf.value", type = i32, automatic = true
// CHECK: talos.sv.statement.rand_sequence
// CHECK-NEXT: talos.sv.rand_seq.frozen_production <{{.*}}formal_arguments = []{{.*}}referenced_path = "m.main"{{.*}}referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5::@s6.main{{.*}}rule_item_counts = array<i64: 1>{{.*}}rule_variables =
// CHECK: talos.sv.rand_seq.item <{{.*}}target_path = "m.leaf"
// CHECK: talos.sv.rand_seq.frozen_production <{{.*}}formal_arguments = [{{.*}}default_operand_count = 1 : i64{{.*}}referenced_path = "m.leaf.value"{{.*}}referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5::@s8.leaf::@s9.value{{.*}}]{{.*}}referenced_path = "m.leaf"
// CHECK-NEXT: talos.sv.expression.integer_literal <{{.*}}constant_value = "7"
// CHECK: talos.sv.rand_seq.code_block
// CHECK-NEXT: talos.sv.statement.block
