// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A class method that drives a net through a clocking output takes the driver
// of the output from its context, not from an argument, because a method has
// the signature of the method it overrides (IEEE 1800-2023 8.20, 14.16).
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[CONTEXT:[^:]+]]: !simulation.context
// CHECK-NOT: !simulation.driver
// CHECK-SAME: simulation.class_method
// CHECK: %[[DRIVER:.+]] = simulation.context.driver %[[CONTEXT]][0] : !simulation.driver<!simulation.logic<1>>
// CHECK: simulation.spawn @unit_0.$clocking_output.{{[0-9]+}}(%[[CONTEXT]], %[[DRIVER]],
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
        talos.sv.type.class_type @s9.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "m.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 12 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s9.C>, this_variable_path = "m.C::this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s9.C::@s27.this}> {
          talos.sv.symbol.subroutine @s10.f <{hierarchical_name = "m.C::f", is_declared_virtual, is_virtual, name = "f", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "m.C::f.this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s9.C::@s10.f::@s11.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "m.cb.n", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.cb::@s8.n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "m.clk", clocking_event_symbol = @s1.$root::@s3.m::@s4.m::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "m.n", clocking_source_symbol = @s1.$root::@s3.m::@s4.m::@s6.n, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {}
                talos.sv.expression.conversion <{node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s11.this <{hierarchical_name = "m.C::f.this", is_compiler_generated, is_const, name = "this", node_id = 20 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s9.C>}> {}
          }
          talos.sv.symbol.variable @s27.this <{hierarchical_name = "m.C::this", is_compiler_generated, is_const, name = "this", node_id = 51 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s9.C>}> {}
        }
        talos.sv.symbol.statement_block @s24 <{block_kind = 0 : i32, hierarchical_name = "m", node_id = 41 : i64}> {
          talos.sv.symbol.variable @s25.c <{hierarchical_name = "m.c", name = "c", node_id = 42 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s9.C>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 43 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s9.C>}> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.procedural_block @s26 <{hierarchical_name = "m", node_id = 44 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.m::@s4.m::@s24, node_id = 45 : i64}> {
            talos.sv.statement.list <{node_id = 46 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 47 : i64, referenced_path = "m.c", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s24::@s25.c}> {}
              talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 49 : i64, referenced_path = "m.C::f", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s9.C::@s10.f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "m.c", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s24::@s25.c, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s9.C>}> attributes {is_signed = false} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
