// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=false | FileCheck %s --check-prefix=NETS --implicit-check-not='net.decl {{.*}}hierarchy "top.u_free'

// Only the port that SDF delays, the ports in its group, and those of module
// paths are separate nets (IEEE 1800-2023 32.4.4).

// CHECK-DAG: simulation.net.decl [[FREE:[0-9]+]] {{.*}}hierarchy "top.f"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.p"
// CHECK-DAG: simulation.port.decl {{.*}}source [[FREE]] net = true {{.*}}hierarchy "top.u_free.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.d.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.d.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.p.a"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "top.p.y"

// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.d.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.d.l.p"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.p.a"
// NETS-DAG: simulation.net.decl {{.*}}hierarchy "top.p.y"

!l = !talos.integral<1, false, true, 0 : 0, logic>
!w = !talos.ranged_packed_array<143 : 0 x !l>
!i = !talos.integral<32, true, false, 31 : 0, int>
!s = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>

talos.sv.symbol.root @r <{node_id = 1 : i64}> attributes {sdf_table = "2 1 100 100 6 3:top3:top1 1 10:top.u_free3:mid1 1 12:top.u_free.l4:leaf1 1 5:top.d3:mid1 1 7:top.d.l4:leaf1 1 5:top.p4:path1 1 0 0 6 1 1:p0 1 1 0 0 0 0 0 0 0 2 1:p0 1 1 0 0 0 0 0 0 0 3 1:p0 1 1 1 1 0 0 0 16777215 0 4 1:p0 1 1 0 0 0 0 0 0 0 5 1:a0 1 1 0 0 0 0 0 0 0 5 1:y1 1 0 0 0 0 0 0 0 0 1 2 4294967295 13:free.sdf:2:530 0 0 0 0 "} {
  talos.sv.symbol.instance @t <{name = "top", node_id = 2 : i64}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
      // Undelayed 144-bit port chain shares top.f.
      talos.sv.symbol.net @f <{hierarchical_name = "top.f", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !w}> {}
      talos.sv.symbol.instance @uf <{name = "u_free", node_id = 5 : i64}> {
        talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.u_free.p", formal_symbol = @r::@t::@b::@uf::@m1::@p1, formal_type = !w, internal_path = "top.u_free.p", internal_symbol = @r::@t::@b::@uf::@m1::@n1, is_ansi = true, is_net = true, node_id = 6 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 0 : i32} {} {
          talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "top.f", referenced_symbol = @r::@t::@b::@f, semantic_type = !w}> {}
        }
        talos.sv.symbol.instance_body @m1 <{hierarchical_name = "top.u_free", node_id = 8 : i64}> {
          talos.sv.symbol.port @p1 <{direction = 0 : i32, node_id = 9 : i64, semantic_type = !w}> {}
          talos.sv.symbol.net @n1 <{hierarchical_name = "top.u_free.p", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !w}> attributes {inferred_input_net} {}
          talos.sv.symbol.instance @l1 <{name = "l", node_id = 11 : i64}> {
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.u_free.l.p", formal_symbol = @r::@t::@b::@uf::@m1::@l1::@lb1::@p2, formal_type = !w, internal_path = "top.u_free.l.p", internal_symbol = @r::@t::@b::@uf::@m1::@l1::@lb1::@n2, is_ansi = true, is_net = true, node_id = 12 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 1 : i32} {} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.u_free.p", referenced_symbol = @r::@t::@b::@uf::@m1::@n1, semantic_type = !w}> {}
            }
            talos.sv.symbol.instance_body @lb1 <{hierarchical_name = "top.u_free.l", node_id = 14 : i64}> {
              talos.sv.symbol.port @p2 <{direction = 0 : i32, node_id = 15 : i64, semantic_type = !w}> {}
              talos.sv.symbol.net @n2 <{hierarchical_name = "top.u_free.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 16 : i64, semantic_type = !w}> attributes {inferred_input_net} {}
            }
          }
        }
      }
      // SDF-delayed 144-bit port chain keeps separate nets.
      talos.sv.symbol.net @la <{hierarchical_name = "top.late", is_implicit = false, net_kind = 1 : i32, node_id = 17 : i64, semantic_type = !w}> {}
      talos.sv.symbol.instance @ul <{name = "d", node_id = 18 : i64}> {
        talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.d.p", formal_symbol = @r::@t::@b::@ul::@m2::@p3, formal_type = !w, internal_path = "top.d.p", internal_symbol = @r::@t::@b::@ul::@m2::@n3, is_ansi = true, is_net = true, node_id = 19 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = array<i64: 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1>, sdf_row = 2 : i32} {} {
          talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.late", referenced_symbol = @r::@t::@b::@la, semantic_type = !w}> {}
        }
        talos.sv.symbol.instance_body @m2 <{hierarchical_name = "top.d", node_id = 21 : i64}> {
          talos.sv.symbol.port @p3 <{direction = 0 : i32, node_id = 22 : i64, semantic_type = !w}> {}
          talos.sv.symbol.net @n3 <{hierarchical_name = "top.d.p", is_implicit = false, net_kind = 1 : i32, node_id = 23 : i64, semantic_type = !w}> attributes {inferred_input_net} {}
          talos.sv.symbol.instance @l2 <{name = "l", node_id = 24 : i64}> {
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.d.l.p", formal_symbol = @r::@t::@b::@ul::@m2::@l2::@lb2::@p4, formal_type = !w, internal_path = "top.d.l.p", internal_symbol = @r::@t::@b::@ul::@m2::@l2::@lb2::@n4, is_ansi = true, is_net = true, node_id = 25 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 3 : i32} {} {
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.d.p", referenced_symbol = @r::@t::@b::@ul::@m2::@n3, semantic_type = !w}> {}
            }
            talos.sv.symbol.instance_body @lb2 <{hierarchical_name = "top.d.l", node_id = 27 : i64}> {
              talos.sv.symbol.port @p4 <{direction = 0 : i32, node_id = 28 : i64, semantic_type = !w}> {}
              talos.sv.symbol.net @n4 <{hierarchical_name = "top.d.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 29 : i64, semantic_type = !w}> attributes {inferred_input_net} {}
            }
          }
        }
      }
      // Module path ports stay separate nets.
      talos.sv.symbol.net @pa <{hierarchical_name = "top.pa", is_implicit = false, net_kind = 1 : i32, node_id = 30 : i64, semantic_type = !l}> {}
      talos.sv.symbol.net @py <{hierarchical_name = "top.py", is_implicit = false, net_kind = 1 : i32, node_id = 31 : i64, semantic_type = !l}> {}
      talos.sv.symbol.instance @up <{name = "p", node_id = 32 : i64}> {
        talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "top.p.a", formal_symbol = @r::@t::@b::@up::@pb::@p5, formal_type = !l, internal_path = "top.p.a", internal_symbol = @r::@t::@b::@up::@pb::@n5, is_ansi = true, is_net = true, node_id = 33 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 4 : i32} {} {
          talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.pa", referenced_symbol = @r::@t::@b::@pa, semantic_type = !l}> {}
        }
        talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_ordinal = 1 : i64, formal_path = "top.p.y", formal_symbol = @r::@t::@b::@up::@pb::@p6, formal_type = !l, internal_path = "top.p.y", internal_symbol = @r::@t::@b::@up::@pb::@n6, is_ansi = true, is_net = true, node_id = 35 : i64, provenance = 0 : i32}> attributes {sdf_row = 5 : i32} {} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !l}> {
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.py", referenced_symbol = @r::@t::@b::@py, semantic_type = !l}> {}
            talos.sv.expression.empty_argument <{node_id = 38 : i64, semantic_type = !l}> {}
          }
        }
        talos.sv.symbol.instance_body @pb <{hierarchical_name = "top.p", node_id = 39 : i64}> {
          talos.sv.symbol.port @p5 <{direction = 0 : i32, node_id = 40 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @n5 <{hierarchical_name = "top.p.a", is_implicit = false, net_kind = 1 : i32, node_id = 41 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
          talos.sv.symbol.port @p6 <{direction = 1 : i32, node_id = 42 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @n6 <{hierarchical_name = "top.p.y", is_implicit = false, net_kind = 1 : i32, node_id = 43 : i64, semantic_type = !l}> {}
          talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top.p", node_id = 44 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !l}> {
              talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.p.y", referenced_symbol = @r::@t::@b::@up::@pb::@n6, semantic_type = !l}> {}
              talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.p.a", referenced_symbol = @r::@t::@b::@up::@pb::@n5, semantic_type = !l}> {}
            }
          }
          talos.sv.symbol.specify_block @sb <{hierarchical_name = "top.p", node_id = 48 : i64}> {
            talos.sv.symbol.timing_path @tp <{hierarchical_name = "top.p", node_id = 49 : i64}> attributes {sdf_row = 0 : i32, talos.simple_timing_path, timing_connection_full = false, timing_delay_count = 1 : i64, timing_delay_fs = array<i64: 1>, timing_delay_invariant, timing_edge_identifier = 0 : i32, timing_edge_polarity = 0 : i32, timing_input_count = 1 : i64, timing_input_path = "top.p.a", timing_input_paths = ["top.p.a"], timing_input_terminals = [{low = 0 : i64, lsb = 0 : i64, path = "top.p.a", root_width = 1 : i64, width = 1 : i64}], timing_input_widths = array<i64: 1>, timing_output_count = 1 : i64, timing_output_path = "top.p.y", timing_output_terminal = {low = 0 : i64, lsb = 0 : i64, path = "top.p.y", root_width = 1 : i64, width = 1 : i64}, timing_output_width = 1 : i64, timing_polarity = 0 : i32, timing_source_delay_count = 1 : i64, timing_source_terminals, timing_state_dependent = false} {
              talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.p.a", referenced_symbol = @r::@t::@b::@up::@pb::@n5, semantic_type = !l}> {}
              talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.p.y", referenced_symbol = @r::@t::@b::@up::@pb::@n6, semantic_type = !l}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 52 : i64, semantic_type = !i}> {}
            }
          }
        }
      }
      talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 53 : i64, procedure_kind = 0 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 55 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_symbol = @r::@t::@b}> attributes {talos.sdf_compile_time_applied} {
            talos.sv.expression.string_literal <{constant_value = "free.sdf", node_id = 56 : i64, semantic_type = !s}> {}
          }
        }
      }
    }
  }
}
