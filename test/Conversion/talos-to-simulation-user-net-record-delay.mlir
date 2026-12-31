// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

!s = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 160, 160, 0, [
  {name = "r", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real},
  {name = "v", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 2 x !talos.shortreal>}]>
module {
  talos.sv.symbol.definition @top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "top", name = "top"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @i <{node_id = 3 : i64, hierarchical_name = "top", is_uninstantiated = false, name = "top", referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "top", name = "top"}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000 : i64} {
        talos.sv.type.net_type @t <{data_type = !s, hierarchical_name = "top.t", is_builtin = false, name = "t", net_kind = 14 : i32, node_id = 5 : i64, semantic_type = !s}> {}
        talos.sv.symbol.variable @src <{node_id = 6 : i64, hierarchical_name = "top.src", name = "src", lifetime = 1 : i32, semantic_type = !s}> {}
        talos.sv.symbol.net @w <{hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 14 : i32, nettype_path = "top.t", nettype_symbol = @root::@i::@body::@t, node_id = 7 : i64, semantic_type = !s}> {}
        talos.sv.symbol.continuous_assign @delayed <{node_id = 8 : i64, hierarchical_name = "top", delay_fs = array<i64: 2000>}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000 : i64} {
          talos.sv.expression.assignment <{node_id = 9 : i64, assignment_kind = 0 : i32, semantic_type = !s}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.w", referenced_symbol = @root::@i::@body::@w, semantic_type = !s}> {}
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.src", referenced_symbol = @root::@i::@body::@src, semantic_type = !s}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.time.constant 2
// CHECK: simulation.driver.drive_inertial {{.*}} vector = true {{.*}}simulation.user_net_raw_drive{{.*}}!simulation.driver<!simulation.unpacked_struct
