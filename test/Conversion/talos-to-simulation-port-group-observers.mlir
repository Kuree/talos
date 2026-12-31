// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// Ports in a group of connected nets stay nets when a force, release,
// $countdrivers, %v, $monitor, unknown format, module path, or timing check
// uses one of the nets (IEEE 1800-2023 10.6.2, 21.2.1.4, 21.3.3, 30.4, 31.2,
// D.2). Forcing a variable or reading a net in a force RHS does not affect it.
// A concatenation keeps each observer test independent of whole-net sharing.
// CHECK-DAG: simulation.net.decl [[FREE:[0-9]+]] {{.*}}hierarchy "t.free"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "t.uf.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "t.uf.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.forced"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.ui.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.ui.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.released"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.counted"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.shown"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.monitored"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.formatted"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.s.a"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.s.y"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.pa"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.py"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.s.d"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.s.c"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.cd"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u.ck"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "t.u.var"

!l1 = !talos.integral<1, false, true, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!s2 = !talos.ranged_packed_array<15 : 0 x !b1>
module {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @tb <{hierarchical_name = "t", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @free <{hierarchical_name = "t.free", is_implicit = false, net_kind = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @forced <{hierarchical_name = "t.forced", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @inner <{hierarchical_name = "t.inner", is_implicit = false, net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @released <{hierarchical_name = "t.released", is_implicit = false, net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @counted <{hierarchical_name = "t.counted", is_implicit = false, net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @shown <{hierarchical_name = "t.shown", is_implicit = false, net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @monitored <{hierarchical_name = "t.monitored", is_implicit = false, net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @formatted <{hierarchical_name = "t.formatted", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @pa <{hierarchical_name = "t.pa", is_implicit = false, net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @py <{hierarchical_name = "t.py", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @cd <{hierarchical_name = "t.cd", is_implicit = false, net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @ck <{hierarchical_name = "t.ck", is_implicit = false, net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.variable @var <{node_id = 15 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.variable @fmt <{node_id = 16 : i64, semantic_type = !talos.string}> {}
        // Unobserved 2-level net chain shares t.free.
        talos.sv.symbol.instance @uf <{node_id = 20 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.uf.p", formal_symbol = @ufp, formal_type = !l1, internal_path = "t.uf.p", is_ansi = true, is_net = true, node_id = 21 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.free", referenced_symbol = @free, semantic_type = !l1}> {} }
          talos.sv.symbol.instance_body @ufb <{hierarchical_name = "t.uf", node_id = 23 : i64}> {
            talos.sv.symbol.port @ufp <{direction = 0 : i32, node_id = 24 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @ufn <{hierarchical_name = "t.uf.p", is_implicit = false, net_kind = 1 : i32, node_id = 25 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @ufl <{node_id = 26 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.uf.l.p", formal_symbol = @uflp, formal_type = !l1, internal_path = "t.uf.l.p", is_ansi = true, is_net = true, node_id = 27 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.uf.p", referenced_symbol = @ufn, semantic_type = !l1}> {} }
              talos.sv.symbol.instance_body @uflb <{hierarchical_name = "t.uf.l", node_id = 29 : i64}> {
                talos.sv.symbol.port @uflp <{direction = 0 : i32, node_id = 30 : i64, semantic_type = !l1}> {}
                talos.sv.symbol.net @ufln <{hierarchical_name = "t.uf.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 31 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
              }
            }
          }
        }
        // 2-level chain with hierarchical force on inner leaf keeps both levels.
        talos.sv.symbol.instance @ui <{hierarchical_name = "t.ui", node_id = 32 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.ui.p", formal_symbol = @uip, formal_type = !l1, internal_path = "t.ui.p", is_ansi = true, is_net = true, node_id = 33 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 34 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "t.inner", referenced_symbol = @inner, semantic_type = !l1}> {} } }
          talos.sv.symbol.instance_body @uib <{hierarchical_name = "t.ui", node_id = 36 : i64}> {
            talos.sv.symbol.port @uip <{direction = 0 : i32, node_id = 37 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @uin <{hierarchical_name = "t.ui.p", is_implicit = false, net_kind = 1 : i32, node_id = 38 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @uil <{hierarchical_name = "t.ui.l", node_id = 39 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.ui.l.p", formal_symbol = @uilp, formal_type = !l1, internal_path = "t.ui.l.p", is_ansi = true, is_net = true, node_id = 40 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 41 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.ui.p", referenced_symbol = @uin, semantic_type = !l1}> {} } }
              talos.sv.symbol.instance_body @uilb <{hierarchical_name = "t.ui.l", node_id = 43 : i64}> {
                talos.sv.symbol.port @uilp <{direction = 0 : i32, node_id = 44 : i64, semantic_type = !l1}> {}
                talos.sv.symbol.net @uiln <{hierarchical_name = "t.ui.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 45 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
              }
            }
          }
        }
        // Module path (a -> y) and timing check (d, c) in one specify block.
        talos.sv.symbol.instance @s <{node_id = 46 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.s.a", formal_symbol = @sa, formal_type = !l1, internal_path = "t.s.a", is_ansi = true, is_net = true, node_id = 47 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.pa", referenced_symbol = @pa, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_ordinal = 1 : i64, formal_path = "t.s.y", formal_symbol = @sy, formal_type = !l1, internal_path = "t.s.y", is_ansi = true, is_net = true, node_id = 49 : i64, provenance = 0 : i32}> {} { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 50 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "t.py", referenced_symbol = @py, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 52 : i64, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "t.s.d", formal_symbol = @sd, formal_type = !l1, internal_path = "t.s.d", is_ansi = true, is_net = true, node_id = 53 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "t.cd", referenced_symbol = @cd, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 3 : i64, formal_path = "t.s.c", formal_symbol = @sc, formal_type = !l1, internal_path = "t.s.c", is_ansi = true, is_net = true, node_id = 55 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.ck", referenced_symbol = @ck, semantic_type = !l1}> {} }
          talos.sv.symbol.instance_body @sb <{hierarchical_name = "t.s", node_id = 57 : i64}> {
            talos.sv.symbol.port @sa <{direction = 0 : i32, node_id = 58 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @san <{hierarchical_name = "t.s.a", is_implicit = false, net_kind = 1 : i32, node_id = 59 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @sy <{direction = 1 : i32, node_id = 60 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @syn <{hierarchical_name = "t.s.y", is_implicit = false, net_kind = 1 : i32, node_id = 61 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.port @sd <{direction = 0 : i32, node_id = 62 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @sdn <{hierarchical_name = "t.s.d", is_implicit = false, net_kind = 1 : i32, node_id = 63 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @sc <{direction = 0 : i32, node_id = 64 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @scn <{hierarchical_name = "t.s.c", is_implicit = false, net_kind = 1 : i32, node_id = 65 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.continuous_assign @sca <{hierarchical_name = "t.s", node_id = 66 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 67 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "t.s.y", referenced_symbol = @syn, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "t.s.a", referenced_symbol = @san, semantic_type = !l1}> {} } }
            talos.sv.symbol.specify_block @sp <{node_id = 70 : i64}> {
              talos.sv.symbol.timing_path @tp <{node_id = 71 : i64}> attributes {talos.simple_timing_path, timing_connection_full = false, timing_delay_fs = array<i64: 1000000>, timing_input_count = 1 : i64, timing_input_paths = ["t.s.a"], timing_input_terminals = [{low = 0 : i64, path = "t.s.a", root_width = 1 : i64, width = 1 : i64}], timing_output_count = 1 : i64, timing_output_terminal = {low = 0 : i64, path = "t.s.y", root_width = 1 : i64, width = 1 : i64}, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals} { talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "t.s.a", referenced_symbol = @san, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "t.s.y", referenced_symbol = @syn, semantic_type = !l1}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 74 : i64, semantic_type = !i32}> {} }
              talos.sv.symbol.system_timing_check @tc <{hierarchical_name = "t.s", node_id = 75 : i64}> attributes {simulation.basic_timing_check, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, timing_check_arg_condition_children = array<i64: -1, -1, -1>, timing_check_arg_edge_descriptors = [[], [], []], timing_check_arg_edges = [0 : i32, 1 : i32, 0 : i32], timing_check_arg_effective_edges = array<i32: 0, 1, 0>, timing_check_arg_expression_children = array<i64: 0, 1, 2>, timing_check_arg_is_time = array<i64: 0, 0, 1>, timing_check_arg_time_fs = array<i64: 0, 0, 1000000>, timing_check_kind = 1 : i32} { talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "t.s.d", referenced_symbol = @sdn, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "t.s.c", referenced_symbol = @scn, semantic_type = !l1}> {} talos.sv.expression.integer_literal <{constant_value = "1", node_id = 78 : i64, semantic_type = !i32}> {} }
            }
          }
        }
        // Shared leaf with one port per observer case plus forced variable.
        talos.sv.symbol.instance @u <{hierarchical_name = "t.u", node_id = 90 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.u.forced", formal_symbol = @p0, formal_type = !l1, internal_path = "t.u.forced", is_ansi = true, is_net = true, node_id = 91 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 92 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "t.forced", referenced_symbol = @forced, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "t.u.released", formal_symbol = @p1, formal_type = !l1, internal_path = "t.u.released", is_ansi = true, is_net = true, node_id = 94 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 95 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "t.released", referenced_symbol = @released, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "t.u.counted", formal_symbol = @p2, formal_type = !l1, internal_path = "t.u.counted", is_ansi = true, is_net = true, node_id = 97 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 98 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "t.counted", referenced_symbol = @counted, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 3 : i64, formal_path = "t.u.shown", formal_symbol = @p3, formal_type = !l1, internal_path = "t.u.shown", is_ansi = true, is_net = true, node_id = 100 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 101 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "t.shown", referenced_symbol = @shown, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 4 : i64, formal_path = "t.u.monitored", formal_symbol = @p4, formal_type = !l1, internal_path = "t.u.monitored", is_ansi = true, is_net = true, node_id = 103 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 104 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "t.monitored", referenced_symbol = @monitored, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 5 : i64, formal_path = "t.u.formatted", formal_symbol = @p5, formal_type = !l1, internal_path = "t.u.formatted", is_ansi = true, is_net = true, node_id = 106 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 107 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "t.formatted", referenced_symbol = @formatted, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 6 : i64, formal_path = "t.u.pa", formal_symbol = @p6, formal_type = !l1, internal_path = "t.u.pa", is_ansi = true, is_net = true, node_id = 109 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 110 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "t.pa", referenced_symbol = @pa, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 7 : i64, formal_path = "t.u.py", formal_symbol = @p7, formal_type = !l1, internal_path = "t.u.py", is_ansi = true, is_net = true, node_id = 112 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 113 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "t.py", referenced_symbol = @py, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 8 : i64, formal_path = "t.u.cd", formal_symbol = @p8, formal_type = !l1, internal_path = "t.u.cd", is_ansi = true, is_net = true, node_id = 115 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 116 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "t.cd", referenced_symbol = @cd, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 9 : i64, formal_path = "t.u.ck", formal_symbol = @p9, formal_type = !l1, internal_path = "t.u.ck", is_ansi = true, is_net = true, node_id = 118 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 119 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 120 : i64, referenced_path = "t.ck", referenced_symbol = @ck, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 10 : i64, formal_path = "t.u.var", formal_symbol = @p10, formal_type = !l1, internal_path = "t.u.var", is_ansi = true, is_net = true, node_id = 121 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "t.var", referenced_symbol = @var, semantic_type = !l1}> {} }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "t.u", node_id = 123 : i64}> {
            talos.sv.symbol.port @p0 <{direction = 0 : i32, node_id = 124 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n0 <{hierarchical_name = "t.u.forced", is_implicit = false, net_kind = 1 : i32, node_id = 125 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p1 <{direction = 0 : i32, node_id = 126 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n1 <{hierarchical_name = "t.u.released", is_implicit = false, net_kind = 1 : i32, node_id = 127 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p2 <{direction = 0 : i32, node_id = 128 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n2 <{hierarchical_name = "t.u.counted", is_implicit = false, net_kind = 1 : i32, node_id = 129 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p3 <{direction = 0 : i32, node_id = 130 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n3 <{hierarchical_name = "t.u.shown", is_implicit = false, net_kind = 1 : i32, node_id = 131 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p4 <{direction = 0 : i32, node_id = 132 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n4 <{hierarchical_name = "t.u.monitored", is_implicit = false, net_kind = 1 : i32, node_id = 133 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p5 <{direction = 0 : i32, node_id = 134 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n5 <{hierarchical_name = "t.u.formatted", is_implicit = false, net_kind = 1 : i32, node_id = 135 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p6 <{direction = 0 : i32, node_id = 136 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n6 <{hierarchical_name = "t.u.pa", is_implicit = false, net_kind = 1 : i32, node_id = 137 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p7 <{direction = 0 : i32, node_id = 138 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n7 <{hierarchical_name = "t.u.py", is_implicit = false, net_kind = 1 : i32, node_id = 139 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p8 <{direction = 0 : i32, node_id = 140 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n8 <{hierarchical_name = "t.u.cd", is_implicit = false, net_kind = 1 : i32, node_id = 141 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p9 <{direction = 0 : i32, node_id = 142 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n9 <{hierarchical_name = "t.u.ck", is_implicit = false, net_kind = 1 : i32, node_id = 143 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p10 <{direction = 0 : i32, node_id = 144 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n10 <{hierarchical_name = "t.u.var", is_implicit = false, net_kind = 1 : i32, node_id = 145 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "t", node_id = 150 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 151 : i64}> {
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 152 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 153 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "t.forced", referenced_symbol = @forced, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 155 : i64, referenced_path = "t.free", referenced_symbol = @free, semantic_type = !l1}> {} } }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 156 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 157 : i64, semantic_type = !l1}> { talos.sv.expression.hierarchical_value <{node_id = 158 : i64, referenced_path = "t.ui.l.p", referenced_symbol = @uiln, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 159 : i64, referenced_path = "t.free", referenced_symbol = @free, semantic_type = !l1}> {} } }
            talos.sv.statement.procedural_deassign <{is_release = true, node_id = 160 : i64}> { talos.sv.expression.named_value <{node_id = 161 : i64, referenced_path = "t.released", referenced_symbol = @released, semantic_type = !l1}> {} }
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 162 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 163 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "t.var", referenced_symbol = @var, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 165 : i64, referenced_path = "t.free", referenced_symbol = @free, semantic_type = !l1}> {} } }
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 166 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$countdrivers", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 167 : i64, semantic_type = !b1, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 168 : i64, referenced_path = "t.counted", referenced_symbol = @counted, semantic_type = !l1}> {} }
              talos.sv.statement.expression_statement <{node_id = 169 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 170 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> { talos.sv.expression.string_literal <{constant_value = "%b", node_id = 171 : i64, semantic_type = !s2}> {} talos.sv.expression.binary_op <{node_id = 172 : i64, operator_kind = 7 : i32, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 173 : i64, referenced_path = "t.free", referenced_symbol = @free, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 174 : i64, referenced_path = "t.var", referenced_symbol = @var, semantic_type = !l1}> {} } } }
            }
            talos.sv.statement.expression_statement <{node_id = 175 : i64}> { talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 176 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> { talos.sv.expression.string_literal <{constant_value = "%v", node_id = 177 : i64, semantic_type = !s2}> {} talos.sv.expression.named_value <{node_id = 178 : i64, referenced_path = "t.shown", referenced_symbol = @shown, semantic_type = !l1}> {} } }
            talos.sv.statement.expression_statement <{node_id = 179 : i64}> { talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$monitor", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 180 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> { talos.sv.expression.named_value <{node_id = 181 : i64, referenced_path = "t.monitored", referenced_symbol = @monitored, semantic_type = !l1}> {} } }
            talos.sv.statement.expression_statement <{node_id = 182 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 183 : i64, semantic_type = !talos.string}> { talos.sv.expression.named_value <{node_id = 184 : i64, referenced_path = "t.fmt", referenced_symbol = @fmt, semantic_type = !talos.string}> {} talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$sformatf", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 185 : i64, semantic_type = !talos.string, subroutine_kind = 0 : i32}> { talos.sv.expression.named_value <{node_id = 186 : i64, referenced_path = "t.fmt", referenced_symbol = @fmt, semantic_type = !talos.string}> {} talos.sv.expression.named_value <{node_id = 187 : i64, referenced_path = "t.formatted", referenced_symbol = @formatted, semantic_type = !l1}> {} } } }
          }
        }
      }
    }
  }
}
