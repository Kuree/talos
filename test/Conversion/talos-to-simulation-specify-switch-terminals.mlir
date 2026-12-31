// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A module path delays what its module drives at an output, and a switch of
// that module acts on the inside of the output (IEEE 1800-2023 28.7, 30.6).
// A switch inside a nested child module only reads the parent's output on the
// visible side of the parent's delay, so top.y names only its own driver (not
// inner's nmos input), while top.z names inner's driving nmos output.
// The outputs of one module have the same module number.
//
// module inner(input wire i, output wire o);
//   nmos (o, i, 1'b1);
//   specify (i => o) = 5; endspecify
// endmodule
// module top(input wire a, output wire y, z);
//   assign y = a;
//   inner u(y, z);
//   specify (a => y) = 3; (a => z) = 7; endspecify
// endmodule

// CHECK: simulation.net.pass.decl 0 in {{.*}} 2[0] to 1[0] width 1
// CHECK: timing_path.procedural.register %{{.*}}, %[[Z:[0-9]+]] inputs({{.*}}) sources(%[[Z]] : !simulation.net<!simulation.logic<1>>) site 0
// CHECK-SAME: delays = array<i64: 5,
// CHECK-SAME: module = 0 : i64
// CHECK-SAME: source_runs = array<i64: 1, 0, 0, 1>
// CHECK: timing_path.procedural.register %{{.*}}, %[[Y:[0-9]+]] inputs({{.*}}) sources(%{{[0-9]+}} : !simulation.driver<!simulation.logic<1>>) site 1
// CHECK-SAME: delays = array<i64: 3,
// CHECK-SAME: module = 1 : i64
// CHECK-SAME: source_runs = array<i64: 0, 0, 0, 1>
// CHECK: timing_path.procedural.register %{{.*}}, %[[Z]] inputs({{.*}}) sources(%[[Z]] : !simulation.net<!simulation.logic<1>>) site 2
// CHECK-SAME: delays = array<i64: 7,
// CHECK-SAME: module = 1 : i64

!logic = !talos.integral<1, false, true, 0 : 0, logic>

module {
  talos.sv.symbol.definition @s0.inner <{definition_kind = 0 : i32, hierarchical_name = "inner", name = "inner", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s6.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s7.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.port @s8.y <{direction = 1 : i32, hierarchical_name = "top.y", name = "y", node_id = 8 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s9.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.port @s10.z <{direction = 1 : i32, hierarchical_name = "top.z", name = "z", node_id = 10 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s11.z <{hierarchical_name = "top.z", is_implicit = false, name = "z", net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.continuous_assign @s12 <{hierarchical_name = "top", node_id = 12 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.y", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.y, semantic_type = !logic}> {}
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.a, semantic_type = !logic}> {}
          }
        }
        talos.sv.symbol.instance @s13.u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 16 : i64, referenced_path = "inner", referenced_symbol = @s0.inner}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "i", formal_ordinal = 0 : i64, formal_path = "top.u.i", formal_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s15.i, formal_type = !logic, internal_path = "top.u.i", internal_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s16.i, is_ansi = true, is_net = true, node_id = 17 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.y", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.y, semantic_type = !logic}> {}
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "o", formal_ordinal = 1 : i64, formal_path = "top.u.o", formal_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s17.o, formal_type = !logic, internal_path = "top.u.o", internal_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s18.o, is_ansi = true, is_net = true, node_id = 19 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.z, semantic_type = !logic}> {}
              talos.sv.expression.empty_argument <{node_id = 22 : i64, semantic_type = !logic}> {}
            }
          }
          talos.sv.symbol.instance_body @s14.inner <{hierarchical_name = "top.u", name = "inner", node_id = 23 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s15.i <{direction = 0 : i32, hierarchical_name = "top.u.i", name = "i", node_id = 24 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @s16.i <{hierarchical_name = "top.u.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 25 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.port @s17.o <{direction = 1 : i32, hierarchical_name = "top.u.o", name = "o", node_id = 26 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @s18.o <{hierarchical_name = "top.u.o", is_implicit = false, name = "o", net_kind = 1 : i32, node_id = 27 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.primitive_instance @s19 <{hierarchical_name = "top.u", node_id = 28 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.u.o", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s18.o, semantic_type = !logic}> {}
                talos.sv.expression.empty_argument <{node_id = 31 : i64, semantic_type = !logic}> {}
              }
              talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.u.i", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s16.i, semantic_type = !logic}> {}
              talos.sv.expression.conversion <{node_id = 33 : i64, semantic_type = !logic}> attributes {folded_constant = "1'b1", is_implicit = true} {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 34 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
              }
            }
            talos.sv.symbol.specify_block @s20 <{hierarchical_name = "top.u", node_id = 35 : i64}> {
              talos.sv.symbol.timing_path @s21 <{hierarchical_name = "top.u", node_id = 36 : i64}> attributes {talos.simple_timing_path, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 5000000>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "top.u.i", timing_input_paths = ["top.u.i"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.u.i", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "top.u.o", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.u.o", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.u.i", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s16.i, semantic_type = !logic}> {}
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.u.o", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.u::@s14.inner::@s18.o, semantic_type = !logic}> {}
                talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              }
            }
          }
        }
        talos.sv.symbol.specify_block @s22 <{hierarchical_name = "top", node_id = 40 : i64}> {
          talos.sv.symbol.timing_path @s23 <{hierarchical_name = "top", node_id = 41 : i64}> attributes {talos.simple_timing_path, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 3000000>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "top.a", timing_input_paths = ["top.a"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.a", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "top.y", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.y", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
            talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.a, semantic_type = !logic}> {}
            talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.y", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.y, semantic_type = !logic}> {}
            talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.symbol.timing_path @s24 <{hierarchical_name = "top", node_id = 45 : i64}> attributes {talos.simple_timing_path, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 7000000>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "top.a", timing_input_paths = ["top.a"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.a", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "top.z", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.z", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
            talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.a, semantic_type = !logic}> {}
            talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.z, semantic_type = !logic}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
        }
      }
    }
  }
}
