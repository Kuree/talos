// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 14.15. The unit arming each event reads the index.
// The observer takes its value and watches only the published vector.
//
// out <= @(posedge cb.v[s.triggered]) 1;  (9.4.4, 9.4.5)
// CHECK: simulation.func private @{{.*}}$nba_event.{{.*}}(
// CHECK: %[[END:.*]] = simulation.event.triggered
// CHECK: simulation.observer.bind {{.*}}%[[SAMPLE:[^,]+]], %[[END]], %[[SAMPLE]] :
// CHECK: simulation.suspend.observe
//
// @(posedge cb.v[P]); P acquires a constant spelling in the cloned unit.
// CHECK: %[[P:.*]] = arith.constant true
// CHECK: simulation.observer.bind {{.*}}, %[[P]],
// CHECK: simulation.suspend.observe
//
// covergroup cg @(posedge cb.v[cb.i]); (14.13, 19.3)
// CHECK: %[[INDEX:.*]] = simulation.assert.clocked_sample_read {{.*}} -> i1
// CHECK: %[[BOX:.*]] = simulation.container.create
// CHECK: simulation.container.write %[[BOX]], {{.*}}, %[[INDEX]]
// CHECK: simulation.observer.bind {{.*}}, %[[BOX]],
// CHECK: simulation.covergroup.clock_event.register

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!vec = !talos.ranged_packed_array<1 : 0 x !bit>
!cg = !talos.covergroup_handle<@root::@body::@cg>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.variable @i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @out <{hierarchical_name = "top.out", lifetime = 1 : i32, name = "out", node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.parameter @P <{constant_value = "1'b1", hierarchical_name = "top.P", name = "P", node_id = 8 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.clocking_block @cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 9 : i64}> {
          talos.sv.symbol.clock_var @data <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.v", input_edge = 0 : i32, lifetime = 1 : i32, name = "v", node_id = 10 : i64, output_edge = 0 : i32, semantic_type = !vec}> {}
          talos.sv.symbol.clock_var @index <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.i", input_edge = 0 : i32, lifetime = 1 : i32, name = "i", node_id = 11 : i64, output_edge = 0 : i32, semantic_type = !bit}> {}
        }
        talos.sv.symbol.sequence @s <{has_default_instance = true, hierarchical_name = "top.s", name = "s", node_id = 12 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
          talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = true, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 13 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !talos.sequence}> {
            talos.sv.assertion.clocking <{node_id = 14 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 15 : i64}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !bit}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", is_declared_unsized = false, node_id = 18 : i64, semantic_type = !bit}> {}
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @nba <{hierarchical_name = "top", node_id = 19 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 21 : i64, semantic_type = !bit}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 22 : i64}> {
                talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.cb.v", referenced_symbol = @root::@top::@body::@cb::@data, semantic_type = !vec}> attributes {clocking_variable, clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @root::@top::@body::@clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_source_path = "top.v", clocking_source_symbol = @root::@top::@body::@v, clocking_time_precision_fs = 1 : i64, clocking_time_unit_fs = 1 : i64} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
                    talos.sv.expression.assertion_instance <{argument_count = 0 : i64, argument_formal_paths = [], argument_formal_symbols = [], argument_kinds = array<i64>, has_expanded_body = false, is_recursive_property = false, local_variable_count = 0 : i64, local_variable_has_initializer = array<i64>, local_variable_paths = [], local_variable_symbols = [], node_id = 26 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !talos.sequence}> {}
                  }
                }
              }
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.out", referenced_symbol = @root::@top::@body::@out, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "1'b1", is_declared_unsized = false, node_id = 28 : i64, semantic_type = !bit}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @waiter <{hierarchical_name = "top", node_id = 29 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.timed <{node_id = 30 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 31 : i64}> {
              talos.sv.expression.element_select <{node_id = 32 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.cb.v", referenced_symbol = @root::@top::@body::@cb::@data, semantic_type = !vec}> attributes {clocking_variable, clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @root::@top::@body::@clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_source_path = "top.v", clocking_source_symbol = @root::@top::@body::@v, clocking_time_precision_fs = 1 : i64, clocking_time_unit_fs = 1 : i64} {}
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.P", referenced_symbol = @root::@top::@body::@P, semantic_type = !bit}> {}
              }
            }
            talos.sv.statement.empty <{node_id = 35 : i64}> {}
          }
        }
        talos.sv.type.covergroup_type @cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 1 : i32, has_coverage_event = true, hierarchical_name = "top.cg", name = "cg", node_id = 36 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !cg}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 37 : i64}> {
            talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.cb.v", referenced_symbol = @root::@top::@body::@cb::@data, semantic_type = !vec}> attributes {clocking_variable, clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @root::@top::@body::@clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_source_path = "top.v", clocking_source_symbol = @root::@top::@body::@v, clocking_time_precision_fs = 1 : i64, clocking_time_unit_fs = 1 : i64} {}
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.cb.i", referenced_symbol = @root::@top::@body::@cb::@index, semantic_type = !bit}> attributes {clocking_variable, clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @root::@top::@body::@clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_source_path = "top.i", clocking_source_symbol = @root::@top::@body::@i, clocking_time_precision_fs = 1 : i64, clocking_time_unit_fs = 1 : i64} {}
            }
          }
          talos.sv.symbol.covergroup_body @points <{hierarchical_name = "top.cg", node_id = 41 : i64, option_count = 0 : i64}> {}
        }
        talos.sv.symbol.variable @inst <{hierarchical_name = "top.inst", lifetime = 1 : i32, name = "inst", node_id = 42 : i64, semantic_type = !cg}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 43 : i64, semantic_type = !cg}> {}
        }
      }
    }
  }
}
