// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 vpi=read' | FileCheck %s

!logic = !talos.integral<1, false, true, 0 : 0, logic>
#comb = {name = "udp_comb", port_names = ["y", "a"], port_directions = array<i64: 1, 0>, is_sequential = false, is_edge_sensitive = false, table_inputs = ["0", "1"], table_states = array<i64: 0, 0>, table_outputs = array<i64: 48, 49>, table_edges = array<i64: 0, 0>}
#seq = {name = "udp_seq", port_names = ["q", "a"], port_directions = array<i64: 2, 0>, is_sequential = true, is_edge_sensitive = true, init_value = "1'b0", table_inputs = ["(xb)"], table_states = array<i64: 63>, table_outputs = array<i64: 49>, table_edges = array<i64: 1>}
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.primitive @udp_comb <{hierarchical_name = "udp_comb", name = "udp_comb", node_id = 1 : i64}> attributes {udp_metadata = #comb, simulation.vpi_udp_rows = [array<i16: 12288, 12288>, array<i16: 12544, 12544>]} {}
  talos.sv.symbol.primitive @udp_seq <{hierarchical_name = "udp_seq", name = "udp_seq", node_id = 2 : i64}> attributes {udp_metadata = #seq, simulation.vpi_udp_rows = [array<i16: 30783, 16128, 12544>], simulation.vpi_udp_initial = loc("udp.sv":1:1)} {}
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 3 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 4 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "top", referenced_symbol = @top_def, node_id = 5 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> {
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", name = "a", net_kind = 1 : i32, is_implicit = false, semantic_type = !logic, node_id = 7 : i64}> {}
        talos.sv.symbol.net @y <{hierarchical_name = "top.y", name = "y", net_kind = 1 : i32, is_implicit = false, semantic_type = !logic, node_id = 8 : i64}> {}
        talos.sv.symbol.primitive_instance @u0 <{hierarchical_name = "top.u0", name = "u0", node_id = 9 : i64}> attributes {primitive_name = "udp_comb", time_unit_fs = 1000000 : i64, time_precision_fs = 1000000 : i64, udp_metadata = #comb, simulation.vpi_udp_definition = @udp_comb} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, semantic_type = !logic, node_id = 10 : i64}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{referenced_path = "top.y", referenced_symbol = @root::@top_i::@body::@y, semantic_type = !logic, node_id = 11 : i64}> attributes {is_signed = false} {}
            talos.sv.expression.empty_argument <{semantic_type = !logic, node_id = 12 : i64}> {}
          }
          talos.sv.expression.named_value <{referenced_path = "top.a", referenced_symbol = @root::@top_i::@body::@a, semantic_type = !logic, node_id = 13 : i64}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.primitive_instance @u1 <{hierarchical_name = "top.u1", name = "u1", node_id = 14 : i64}> attributes {primitive_name = "udp_comb", time_unit_fs = 1000000 : i64, time_precision_fs = 1000000 : i64, udp_metadata = #comb, simulation.vpi_udp_definition = @udp_comb} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, semantic_type = !logic, node_id = 15 : i64}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{referenced_path = "top.y", referenced_symbol = @root::@top_i::@body::@y, semantic_type = !logic, node_id = 16 : i64}> attributes {is_signed = false} {}
            talos.sv.expression.empty_argument <{semantic_type = !logic, node_id = 17 : i64}> {}
          }
          talos.sv.expression.named_value <{referenced_path = "top.a", referenced_symbol = @root::@top_i::@body::@a, semantic_type = !logic, node_id = 18 : i64}> attributes {is_signed = false} {}
        }
      }
    }
  }
}

// CHECK: simulation.vpi_object.anchor @[[FIRST:[^ ]+]] id {{[0-9]+}} type 65 {{.*}} hierarchy "top.u0"
// CHECK: simulation.vpi_object.anchor @[[SECOND:[^ ]+]] id {{[0-9]+}} type 65 {{.*}} hierarchy "top.u1"
// CHECK: simulation.vpi_definition.decl @[[COMB:[^ ]+]] type 66 name "udp_comb" primitive_type 28
// CHECK-NEXT: simulation.vpi_object.anchor @[[COMB_HANDLE:[^ ]+]] id {{[0-9]+}} type 66 in 0 {{.*}}primitive_input_count = 1 : i64
// CHECK-NEXT: simulation.vpi_definition.bind @[[COMB_HANDLE]] to @[[COMB]]
// CHECK-NEXT: simulation.vpi_object.anchor @[[IO:[^ ]+]] id {{[0-9]+}} type 28 in 0 parent @[[COMB_HANDLE]] ordinal 0 {{.*}} debug "y" {{.*}}simulation.vpi_io_direction = 2 : i32
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[IO]]> selector 66 handle ordinal 0 to <kind = symbol, symbol = @[[COMB_HANDLE]]>
// CHECK: simulation.vpi_object.anchor {{.*}} type 58 in 0 parent @[[COMB_HANDLE]] ordinal 2 {{.*}}simulation.vpi_udp_row = array<i16: 12288, 12288>
// CHECK: simulation.vpi_definition.decl @[[SEQ:[^ ]+]] type 66 name "udp_seq" primitive_type 27
// CHECK-NEXT: simulation.vpi_object.anchor @[[SEQ_HANDLE:[^ ]+]] id {{[0-9]+}} type 66 in 0
// CHECK: simulation.vpi_object.anchor {{.*}} type 58 in 0 parent @[[SEQ_HANDLE]] ordinal 2 {{.*}}simulation.vpi_udp_row = array<i16: 30783, 16128, 12544>
// CHECK-NEXT: simulation.vpi_object.anchor {{.*}} type 24 in 0 parent @[[SEQ_HANDLE]] ordinal 3
// CHECK: simulation.vpi_definition.bind @[[FIRST]] to @[[COMB]]
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[FIRST]]> selector 66 handle ordinal 0 to <kind = symbol, symbol = @[[COMB_HANDLE]]>
// CHECK: simulation.vpi_definition.bind @[[SECOND]] to @[[COMB]]
// CHECK: simulation.vpi_object.anchor @[[OUT:[^ ]+]] id {{[0-9]+}} type 46 {{.*}} parent @[[FIRST]] ordinal 0
// CHECK: simulation.vpi_terminal_driver.bind @[[OUT]] low {{[0-9]+}} bit 0
