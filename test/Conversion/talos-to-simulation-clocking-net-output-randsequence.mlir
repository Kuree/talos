// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A production is declared beside its randsequence statement. A net that it
// alone drives through a clocking output has a driver, which the process
// captures (IEEE 1800-2023 14.16, 18.17).
// CHECK: simulation.driver.decl 0 in 1 drives 0 : !simulation.logic<1>
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[DRIVER:[^:]+]]: !simulation.driver<!simulation.logic<1>>
// CHECK: simulation.spawn @unit_0.$clocking_output.{{[0-9]+}}({{%.+}}, %[[DRIVER]],
module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "m.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.net @s6.n <{hierarchical_name = "m.n", is_implicit = false, name = "n", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.clocking_block @s7.cb <{hierarchical_name = "m.cb", is_default = false, is_global = false, name = "cb", node_id = 7 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 8 : i64}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "m.clk", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.clock_var @s8.n <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "m.cb.n", input_edge = 0 : i32, lifetime = 1 : i32, name = "n", node_id = 10 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "m.n", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.statement_block @s9 <{block_kind = 0 : i32, hierarchical_name = "m", node_id = 12 : i64}> {
          talos.sv.symbol.rand_seq_production @s10.p <{hierarchical_name = "m.p", name = "p", node_id = 13 : i64, semantic_type = !talos.void}> attributes {argument_count = 0 : i64, rule_blocks = [@s1.$root::@s3.m::@s4.m::@s9::@s10.p::@s11], rule_count = 1 : i64, rule_has_rand_join_expressions = array<i64: 0>, rule_has_weight_code_blocks = array<i64: 0>, rule_has_weights = array<i64: 0>, rule_is_rand_join = array<i64: 0>, rule_item_counts = array<i64: 1>} {
            talos.sv.symbol.statement_block @s11 <{block_kind = 0 : i32, hierarchical_name = "m.p", node_id = 14 : i64}> {
              talos.sv.symbol.statement_block @s12 <{block_kind = 0 : i32, hierarchical_name = "m.p", node_id = 15 : i64}> {}
            }
            talos.sv.rand_seq.code_block <{node_id = 16 : i64}> attributes {block = @s1.$root::@s3.m::@s4.m::@s9::@s10.p::@s11::@s12, block_path = "m.p"} {
              talos.sv.statement.block <{block_symbol = @s1.$root::@s3.m::@s4.m::@s9::@s10.p::@s11::@s12, node_id = 17 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "m.cb.n", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.cb::@s8.n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "m.clk", clocking_event_symbol = @s1.$root::@s3.m::@s4.m::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "m.n", clocking_source_symbol = @s1.$root::@s3.m::@s4.m::@s6.n, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {}
                    talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.conversion <{node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "m", node_id = 24 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.m::@s4.m::@s9, node_id = 25 : i64}> {
            talos.sv.statement.rand_sequence <{node_id = 26 : i64}> attributes {first_production = @s1.$root::@s3.m::@s4.m::@s9::@s10.p, first_production_path = "m.p", has_first_production = true, production_count = 1 : i64} {}
          }
        }
      }
    }
  }
}
