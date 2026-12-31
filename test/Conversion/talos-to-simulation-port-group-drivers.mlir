// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=false | FileCheck %s --check-prefix=NETS --implicit-check-not='net.decl {{.*}}hierarchy "top.u_free'

// Ports in a group of connected nets stay nets when net kind, drive strength,
// delay, primitive driver, net alias, or an internal driver matters (IEEE
// 1800-2023 6.6, 10.3.4, 23.3.3.1, 28.7, 28.8). Switch controls and gate inputs
// are values. Both sides of a port at a bidirectional switch stay separate nets.
// A concatenation keeps each group test independent of whole-net sharing.
// CHECK-DAG: simulation.net.decl [[FREE:[0-9]+]] {{.*}}hierarchy "top.free"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.pulled"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.ground"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.feeble"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.slow"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.firm"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.up"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.gate"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.uta.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.uta.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.tb"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.u.tc"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.ma"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.mb"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "top.u.mc"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.al"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.bl"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.back"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.u.d"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u.pulled"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u.ground"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u.slow"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.uta.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.uta.l.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u.tb"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.u.d"
!l1 = !talos.integral<1, false, true, 0 : 0, logic>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 0 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 1 : i64}> {
      talos.sv.symbol.instance_body @tb <{hierarchical_name = "top", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @free <{hierarchical_name = "top.free", is_implicit = false, net_kind = 1 : i32, node_id = 3 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @pulled <{hierarchical_name = "top.pulled", is_implicit = false, net_kind = 8 : i32, node_id = 4 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @ground <{hierarchical_name = "top.ground", is_implicit = false, net_kind = 10 : i32, node_id = 5 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @feeble <{drive_strength1 = 3 : i32, hierarchical_name = "top.feeble", is_implicit = false, net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "top.free", referenced_symbol = @free, semantic_type = !l1}> {} }
        talos.sv.symbol.net @slow <{delay_fs = array<i64: 3000000>, hierarchical_name = "top.slow", is_implicit = false, net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.free", referenced_symbol = @free, semantic_type = !l1}> {} talos.sv.timing.delay <{node_id = 10 : i64}> { talos.sv.expression.integer_literal <{constant_value = "3", node_id = 11 : i64, semantic_type = !i32}> {} } }
        talos.sv.symbol.net @firm <{hierarchical_name = "top.firm", is_implicit = false, net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @ca <{drive_strength1 = 2 : i32, hierarchical_name = "top", node_id = 13 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.firm", referenced_symbol = @firm, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.free", referenced_symbol = @free, semantic_type = !l1}> {} } }
        talos.sv.symbol.net @up <{hierarchical_name = "top.up", is_implicit = false, net_kind = 1 : i32, node_id = 17 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @pu <{hierarchical_name = "top", node_id = 18 : i64}> attributes {primitive_name = "pullup"} { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.up", referenced_symbol = @up, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 21 : i64, semantic_type = !l1}> {} } }
        talos.sv.symbol.net @gate <{hierarchical_name = "top.gate", is_implicit = false, net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @ga <{hierarchical_name = "top", node_id = 23 : i64}> attributes {primitive_name = "and"} { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.gate", referenced_symbol = @gate, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !l1}> {} } talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.free", referenced_symbol = @free, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.free", referenced_symbol = @free, semantic_type = !l1}> {} }
        talos.sv.symbol.net @ta <{hierarchical_name = "top.ta", is_implicit = false, net_kind = 1 : i32, node_id = 29 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @tb_n <{hierarchical_name = "top.tb", is_implicit = false, net_kind = 1 : i32, node_id = 30 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @tc <{hierarchical_name = "top.tc", is_implicit = false, net_kind = 1 : i32, node_id = 31 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @tr <{hierarchical_name = "top", node_id = 32 : i64}> attributes {primitive_name = "tranif1"} { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.ta", referenced_symbol = @ta, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 35 : i64, semantic_type = !l1}> {} } talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.tb", referenced_symbol = @tb_n, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 38 : i64, semantic_type = !l1}> {} } talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.tc", referenced_symbol = @tc, semantic_type = !l1}> {} }
        talos.sv.symbol.net @ma <{hierarchical_name = "top.ma", is_implicit = false, net_kind = 1 : i32, node_id = 40 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @mb <{hierarchical_name = "top.mb", is_implicit = false, net_kind = 1 : i32, node_id = 41 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @mc <{hierarchical_name = "top.mc", is_implicit = false, net_kind = 1 : i32, node_id = 42 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @nm <{hierarchical_name = "top", node_id = 43 : i64}> attributes {primitive_name = "nmos"} { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.ma", referenced_symbol = @ma, semantic_type = !l1}> {} talos.sv.expression.empty_argument <{node_id = 46 : i64, semantic_type = !l1}> {} } talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.mb", referenced_symbol = @mb, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.mc", referenced_symbol = @mc, semantic_type = !l1}> {} }
        talos.sv.symbol.net @al <{hierarchical_name = "top.al", is_implicit = false, net_kind = 1 : i32, node_id = 49 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @bl <{hierarchical_name = "top.bl", is_implicit = false, net_kind = 1 : i32, node_id = 50 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net_alias @na <{node_id = 51 : i64}> { talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.al", referenced_symbol = @al, semantic_type = !l1}> {} talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.bl", referenced_symbol = @bl, semantic_type = !l1}> {} }
        talos.sv.symbol.net @back <{hierarchical_name = "top.back", is_implicit = false, net_kind = 1 : i32, node_id = 54 : i64, semantic_type = !l1}> {}
        // Unconstrained 2-level net chain shares top.free.
        talos.sv.symbol.instance @u_free <{node_id = 60 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.u_free.p", formal_symbol = @ufp, formal_type = !l1, internal_path = "top.u_free.p", is_ansi = true, is_net = true, node_id = 61 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.free", referenced_symbol = @free, semantic_type = !l1}> {} }
          talos.sv.symbol.instance_body @ufb <{hierarchical_name = "top.u_free", node_id = 63 : i64}> {
            talos.sv.symbol.port @ufp <{direction = 0 : i32, node_id = 64 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @ufn <{hierarchical_name = "top.u_free.p", is_implicit = false, net_kind = 1 : i32, node_id = 65 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @ufl <{node_id = 66 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.u_free.l.p", formal_symbol = @uflp, formal_type = !l1, internal_path = "top.u_free.l.p", is_ansi = true, is_net = true, node_id = 67 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.u_free.p", referenced_symbol = @ufn, semantic_type = !l1}> {} }
              talos.sv.symbol.instance_body @uflb <{hierarchical_name = "top.u_free.l", node_id = 69 : i64}> {
                talos.sv.symbol.port @uflp <{direction = 0 : i32, node_id = 70 : i64, semantic_type = !l1}> {}
                talos.sv.symbol.net @ufln <{hierarchical_name = "top.u_free.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 71 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
              }
            }
          }
        }
        // 2-level chain at bidirectional switch tranif1 keeps separate nets.
        talos.sv.symbol.instance @uta <{node_id = 72 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.uta.p", formal_symbol = @utap, formal_type = !l1, internal_path = "top.uta.p", is_ansi = true, is_net = true, node_id = 73 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.ta", referenced_symbol = @ta, semantic_type = !l1}> {} }
          talos.sv.symbol.instance_body @utab <{hierarchical_name = "top.uta", node_id = 75 : i64}> {
            talos.sv.symbol.port @utap <{direction = 0 : i32, node_id = 76 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @utan <{hierarchical_name = "top.uta.p", is_implicit = false, net_kind = 1 : i32, node_id = 77 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @utal <{node_id = 78 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.uta.l.p", formal_symbol = @utalp, formal_type = !l1, internal_path = "top.uta.l.p", is_ansi = true, is_net = true, node_id = 79 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.uta.p", referenced_symbol = @utan, semantic_type = !l1}> {} }
              talos.sv.symbol.instance_body @utalb <{hierarchical_name = "top.uta.l", node_id = 81 : i64}> {
                talos.sv.symbol.port @utalp <{direction = 0 : i32, node_id = 82 : i64, semantic_type = !l1}> {}
                talos.sv.symbol.net @utaln <{hierarchical_name = "top.uta.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 83 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
              }
            }
          }
        }
        // Shared leaf with one port per driver/switch/alias case plus internal inout driver d.
        talos.sv.symbol.instance @u <{hierarchical_name = "top.u", node_id = 100 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.u.pulled", formal_symbol = @p0, formal_type = !l1, internal_path = "top.u.pulled", is_ansi = true, is_net = true, node_id = 101 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.pulled", referenced_symbol = @pulled, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "top.u.ground", formal_symbol = @p1, formal_type = !l1, internal_path = "top.u.ground", is_ansi = true, is_net = true, node_id = 103 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "top.ground", referenced_symbol = @ground, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "top.u.feeble", formal_symbol = @p2, formal_type = !l1, internal_path = "top.u.feeble", is_ansi = true, is_net = true, node_id = 105 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 106 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.feeble", referenced_symbol = @feeble, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 3 : i64, formal_path = "top.u.slow", formal_symbol = @p3, formal_type = !l1, internal_path = "top.u.slow", is_ansi = true, is_net = true, node_id = 108 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.slow", referenced_symbol = @slow, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 4 : i64, formal_path = "top.u.firm", formal_symbol = @p4, formal_type = !l1, internal_path = "top.u.firm", is_ansi = true, is_net = true, node_id = 110 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 111 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 112 : i64, referenced_path = "top.firm", referenced_symbol = @firm, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 5 : i64, formal_path = "top.u.up", formal_symbol = @p5, formal_type = !l1, internal_path = "top.u.up", is_ansi = true, is_net = true, node_id = 113 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 114 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.up", referenced_symbol = @up, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 6 : i64, formal_path = "top.u.gate", formal_symbol = @p6, formal_type = !l1, internal_path = "top.u.gate", is_ansi = true, is_net = true, node_id = 116 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 117 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "top.gate", referenced_symbol = @gate, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 7 : i64, formal_path = "top.u.tb", formal_symbol = @p7, formal_type = !l1, internal_path = "top.u.tb", is_ansi = true, is_net = true, node_id = 119 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.named_value <{node_id = 120 : i64, referenced_path = "top.tb", referenced_symbol = @tb_n, semantic_type = !l1}> {} }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 8 : i64, formal_path = "top.u.tc", formal_symbol = @p8, formal_type = !l1, internal_path = "top.u.tc", is_ansi = true, is_net = true, node_id = 121 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 122 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.tc", referenced_symbol = @tc, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 9 : i64, formal_path = "top.u.ma", formal_symbol = @p9, formal_type = !l1, internal_path = "top.u.ma", is_ansi = true, is_net = true, node_id = 124 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 125 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "top.ma", referenced_symbol = @ma, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 10 : i64, formal_path = "top.u.mb", formal_symbol = @p10, formal_type = !l1, internal_path = "top.u.mb", is_ansi = true, is_net = true, node_id = 127 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 128 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "top.mb", referenced_symbol = @mb, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 11 : i64, formal_path = "top.u.mc", formal_symbol = @p11, formal_type = !l1, internal_path = "top.u.mc", is_ansi = true, is_net = true, node_id = 130 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 131 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 132 : i64, referenced_path = "top.mc", referenced_symbol = @mc, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 12 : i64, formal_path = "top.u.al", formal_symbol = @p12, formal_type = !l1, internal_path = "top.u.al", is_ansi = true, is_net = true, node_id = 133 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 134 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 135 : i64, referenced_path = "top.al", referenced_symbol = @al, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 13 : i64, formal_path = "top.u.bl", formal_symbol = @p13, formal_type = !l1, internal_path = "top.u.bl", is_ansi = true, is_net = true, node_id = 136 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 137 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 138 : i64, referenced_path = "top.bl", referenced_symbol = @bl, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 14 : i64, formal_path = "top.u.back", formal_symbol = @p14, formal_type = !l1, internal_path = "top.u.back", is_ansi = true, is_net = true, node_id = 139 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} { talos.sv.expression.concatenation <{node_id = 140 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.back", referenced_symbol = @back, semantic_type = !l1}> {} } }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 15 : i64, formal_path = "top.u.d", formal_symbol = @p15, formal_type = !l1, internal_path = "top.u.d", is_ansi = true, is_net = true, node_id = 142 : i64, provenance = 0 : i32}> {} { talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "top.back", referenced_symbol = @back, semantic_type = !l1}> {} }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "top.u", node_id = 144 : i64}> {
            talos.sv.symbol.port @p0 <{direction = 0 : i32, node_id = 145 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n0 <{hierarchical_name = "top.u.pulled", is_implicit = false, net_kind = 1 : i32, node_id = 146 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p1 <{direction = 0 : i32, node_id = 147 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n1 <{hierarchical_name = "top.u.ground", is_implicit = false, net_kind = 1 : i32, node_id = 148 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p2 <{direction = 0 : i32, node_id = 149 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n2 <{hierarchical_name = "top.u.feeble", is_implicit = false, net_kind = 1 : i32, node_id = 150 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p3 <{direction = 0 : i32, node_id = 151 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n3 <{hierarchical_name = "top.u.slow", is_implicit = false, net_kind = 1 : i32, node_id = 152 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p4 <{direction = 0 : i32, node_id = 153 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n4 <{hierarchical_name = "top.u.firm", is_implicit = false, net_kind = 1 : i32, node_id = 154 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p5 <{direction = 0 : i32, node_id = 155 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n5 <{hierarchical_name = "top.u.up", is_implicit = false, net_kind = 1 : i32, node_id = 156 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p6 <{direction = 0 : i32, node_id = 157 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n6 <{hierarchical_name = "top.u.gate", is_implicit = false, net_kind = 1 : i32, node_id = 158 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p7 <{direction = 0 : i32, node_id = 159 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n7 <{hierarchical_name = "top.u.tb", is_implicit = false, net_kind = 1 : i32, node_id = 160 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p8 <{direction = 0 : i32, node_id = 161 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n8 <{hierarchical_name = "top.u.tc", is_implicit = false, net_kind = 1 : i32, node_id = 162 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p9 <{direction = 0 : i32, node_id = 163 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n9 <{hierarchical_name = "top.u.ma", is_implicit = false, net_kind = 1 : i32, node_id = 164 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p10 <{direction = 0 : i32, node_id = 165 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n10 <{hierarchical_name = "top.u.mb", is_implicit = false, net_kind = 1 : i32, node_id = 166 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p11 <{direction = 0 : i32, node_id = 167 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n11 <{hierarchical_name = "top.u.mc", is_implicit = false, net_kind = 1 : i32, node_id = 168 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p12 <{direction = 0 : i32, node_id = 169 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n12 <{hierarchical_name = "top.u.al", is_implicit = false, net_kind = 1 : i32, node_id = 170 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p13 <{direction = 0 : i32, node_id = 171 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n13 <{hierarchical_name = "top.u.bl", is_implicit = false, net_kind = 1 : i32, node_id = 172 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p14 <{direction = 0 : i32, node_id = 173 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n14 <{hierarchical_name = "top.u.back", is_implicit = false, net_kind = 1 : i32, node_id = 174 : i64, semantic_type = !l1}> attributes {inferred_input_net} {}
            talos.sv.symbol.port @p15 <{direction = 0 : i32, node_id = 175 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.net @n15 <{hierarchical_name = "top.u.d", is_implicit = false, net_kind = 1 : i32, node_id = 176 : i64, semantic_type = !l1}> {}
            talos.sv.symbol.continuous_assign @dca <{hierarchical_name = "top.u", node_id = 177 : i64}> { talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 178 : i64, semantic_type = !l1}> { talos.sv.expression.named_value <{node_id = 179 : i64, referenced_path = "top.u.d", referenced_symbol = @n15, semantic_type = !l1}> {} talos.sv.expression.integer_literal <{constant_value = "1'bz", node_id = 180 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !l1>}> {} } }
          }
        }
      }
    }
  }
}
