// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Adjacent parts of one input can receive independent delays (32.4.4).
// CHECK: simulation.net.pass.decl 0 in 1 1[0] to 0[0] width 3 reversed = false {{.*}}directed = true
// CHECK: procedural.register {{.*}}inputs() {{.*}}delays = array<i64: 2, {{.*}}output_low = 0 : i64, {{.*}}output_width = 1 : i64
// CHECK: procedural.register {{.*}}inputs() {{.*}}delays = array<i64: 5, {{.*}}output_low = 1 : i64, {{.*}}output_width = 2 : i64
// CHECK-NOT: procedural.register

!bus = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
#banks = array<i64:
  1, 0, 1,
  2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
  2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
  2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
  2, 1, 2,
  5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
  5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
  5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5>

module {
  talos.sv.symbol.definition @load <{definition_kind = 0 : i32, hierarchical_name = "load", name = "load", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.instance @t <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {simulation.vpi_definition_name = "top", time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.net @w <{hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !bus}> {}
        talos.sv.symbol.instance @l <{hierarchical_name = "top.l", is_uninstantiated = false, name = "l", node_id = 7 : i64, referenced_path = "load", referenced_symbol = @load}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "i", formal_ordinal = 0 : i64, formal_path = "top.l.i", formal_symbol = @root::@t::@body::@l::@b::@p, formal_type = !bus, internal_path = "top.l.i", internal_symbol = @root::@t::@body::@l::@b::@i, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #banks, sdf_row = 0 : i32} {
          } {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.w", referenced_symbol = @root::@t::@body::@w, semantic_type = !bus}> {}
          }
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.l", name = "load", node_id = 10 : i64}> attributes {simulation.vpi_definition_name = "load", time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @p <{direction = 0 : i32, hierarchical_name = "top.l.i", name = "i", node_id = 11 : i64, semantic_type = !bus}> {}
            talos.sv.symbol.net @i <{hierarchical_name = "top.l.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !bus}> {}
          }
        }
      }
    }
  }
}
