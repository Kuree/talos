// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// A modport exports the high byte of an interface ref port. Both views
// retain the original variable's descriptor and compose their bit offsets.
!word = !talos.integral<16, false, true, 15 : 0, logic>
!byte = !talos.integral<8, false, true, 7 : 0, logic>
!integer = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @bus_def <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @word <{hierarchical_name = "top.word", lifetime = 1 : i32, name = "word", node_id = 5 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @out <{hierarchical_name = "top.out", lifetime = 1 : i32, name = "out", node_id = 6 : i64, semantic_type = !byte}> {}
        talos.sv.symbol.instance @bus <{hierarchical_name = "top.b", is_uninstantiated = false, name = "b", node_id = 7 : i64, referenced_path = "bus", referenced_symbol = @bus_def}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 3 : i32, formal_name = "v", formal_ordinal = 0 : i64, formal_path = "top.b.v", formal_symbol = @root::@top::@body::@bus::@iface::@port, formal_type = !word, internal_path = "top.b.v", internal_symbol = @root::@top::@body::@bus::@iface::@v, is_ansi = true, is_net = false, node_id = 8 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.word", referenced_symbol = @root::@top::@body::@word, semantic_type = !word}> {}
          }
          talos.sv.symbol.instance_body @iface <{hierarchical_name = "top.b", name = "bus", node_id = 10 : i64}> {
            talos.sv.symbol.port @port <{direction = 3 : i32, hierarchical_name = "top.b.v", name = "v", node_id = 11 : i64, semantic_type = !word}> {}
            talos.sv.symbol.variable @v <{hierarchical_name = "top.b.v", lifetime = 1 : i32, name = "v", node_id = 12 : i64, semantic_type = !word}> {}
            talos.sv.symbol.modport @read <{hierarchical_name = "top.b.read", name = "read", node_id = 13 : i64}> {
              talos.sv.symbol.modport_port @hi <{hierarchical_name = "top.b.read.hi", name = "hi", node_id = 14 : i64, semantic_type = !byte}> attributes {direction = 0 : i32} {
                talos.sv.expression.range_select <{node_id = 15 : i64, selection_kind = 0 : i32, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.b.v", referenced_symbol = @root::@top::@body::@bus::@iface::@v, semantic_type = !word}> {}
                  talos.sv.expression.integer_literal <{constant_value = "15", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !integer}> {}
                  talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !integer}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.continuous_assign @drive <{hierarchical_name = "top", node_id = 19 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !byte}> {
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.out", referenced_symbol = @root::@top::@body::@out, semantic_type = !byte}> {}
            talos.sv.expression.hierarchical_value <{node_id = 22 : i64, referenced_path = "top.b.read.hi", referenced_symbol = @root::@top::@body::@bus::@iface::@read::@hi, semantic_type = !byte}> {}
          }
        }
      }
    }
  }
}
// CHECK: simulation.storage.decl [[WORD:[0-9]+]] {{.*}}hierarchy "top.word"
// CHECK: simulation.func private
// CHECK-SAME: descriptor_id = [[WORD]] : i64
// CHECK-SAME: descriptor_low = 8 : i64
// CHECK-SAME: descriptor_packed_low = 8 : i64
