// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' --mlir-print-debuginfo | FileCheck %s

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!word = !talos.ranged_packed_array<7 : 0 x !logic>
!array = !talos.ranged_unpacked_array<2 : 4 x !word>
!int = !talos.integral<32, true, false, 31 : 0, int>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64, hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "top", name = "Top"}> {
        talos.sv.symbol.variable @mem <{node_id = 5 : i64, hierarchical_name = "top.mem", name = "mem", lifetime = 1 : i32, semantic_type = !array}> {}
        talos.sv.symbol.variable @idx <{node_id = 6 : i64, hierarchical_name = "top.idx", name = "idx", lifetime = 1 : i32, semantic_type = !int}> {}
        talos.sv.symbol.net @out <{node_id = 7 : i64, hierarchical_name = "top.out", name = "out", semantic_type = !word, net_kind = 1 : i32, is_implicit = false}> {}
        talos.sv.symbol.continuous_assign @assign <{node_id = 8 : i64, hierarchical_name = "top"}> attributes {time_unit_fs = 1 : i64, time_precision_fs = 1 : i64} {
          talos.sv.expression.assignment <{node_id = 9 : i64, assignment_kind = 0 : i32, semantic_type = !word}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_symbol = @root::@top::@body::@out, referenced_path = "top.out", semantic_type = !word}> {}
            talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !word}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_symbol = @root::@top::@body::@mem, referenced_path = "top.mem", semantic_type = !array}> {}
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_symbol = @root::@top::@body::@idx, referenced_path = "top.idx", semantic_type = !int}> {}
            } loc("selection.sv":7:18)
          }
        }
      }
    }
  }
}

// CHECK-DAG: simulation.storage.decl [[ARRAY:[0-9]+]] {{.*}} hierarchy "top.mem"
// CHECK-DAG: simulation.storage.decl [[INDEX:[0-9]+]] {{.*}} hierarchy "top.idx"
// CHECK: simulation.vpi_expression.decl @[[SELECT:[^ ]+]] {{.*}} type 68 {{.*}} owned_by <kind = statement, id = [[ASSIGN:[0-9]+]] : i64> selector 82 handle
// CHECK-DAG: simulation.vpi_relation.decl <kind = symbol, symbol = @[[SELECT]]> selector 81 handle ordinal 0 to <kind = storage, id = [[ARRAY]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = symbol, symbol = @[[SELECT]]> selector 78 handle ordinal 0 to <kind = storage, id = [[INDEX]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[ASSIGN]] : i64> selector 82 handle ordinal 0 to <kind = symbol, symbol = @[[SELECT]]>
// CHECK: loc("selection.sv":7:18)
