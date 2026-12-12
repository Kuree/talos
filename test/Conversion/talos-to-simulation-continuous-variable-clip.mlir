// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

!bit = !talos.integral<1, false, true, 0 : 0, logic>
!idx = !talos.integral<32, true, false, 31 : 0, int>
!word = !talos.integral<4, false, true, 3 : 0, logic>
module {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.compilation_unit @cu <{node_id = 3 : i64, hierarchical_name = "$unit"}> {}
    talos.sv.symbol.instance @top <{node_id = 4 : i64, hierarchical_name = "top", is_uninstantiated = false, name = "top", referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{node_id = 5 : i64, hierarchical_name = "top", name = "top"}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000 : i64} {
        talos.sv.symbol.variable @src <{node_id = 6 : i64, hierarchical_name = "top.src", name = "src", lifetime = 1 : i32, semantic_type = !word}> {}
        talos.sv.symbol.variable @q <{node_id = 7 : i64, hierarchical_name = "top.q", name = "q", lifetime = 1 : i32, semantic_type = !word}> {}
        talos.sv.symbol.continuous_assign @delayed <{node_id = 8 : i64, hierarchical_name = "top", delay_fs = array<i64: 5000>}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000 : i64} {
          talos.sv.expression.assignment <{node_id = 9 : i64, assignment_kind = 0 : i32, semantic_type = !word}> {
            talos.sv.expression.range_select <{node_id = 10 : i64, selection_kind = 0 : i32, semantic_type = !word}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.q", referenced_symbol = @root::@top::@body::@q, semantic_type = !word}> {}
              talos.sv.expression.integer_literal <{node_id = 12 : i64, constant_value = "1", semantic_type = !idx}> {}
              talos.sv.expression.integer_literal <{node_id = 13 : i64, constant_value = "-2", semantic_type = !idx}> attributes {is_signed = true} {}
            }
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.src", referenced_symbol = @root::@top::@body::@src, semantic_type = !word}> {}
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[SRC:.*]] = simulation.ref.load %arg1
// CHECK-NOT: simulation.ref.load %arg2
// CHECK: %[[REF:.*]] = simulation.ref.extract %arg2 from 0 : {{.*}} -> !simulation.ref<!simulation.logic<2>>
// CHECK: %[[PART:.*]] = simulation.logic.extract %[[SRC]] from 2
// CHECK-NOT: simulation.ref.load %arg2
// CHECK: simulation.continuous.update %[[PART]] to %[[REF]] after
// CHECK-SAME: compare %[[SRC]] : !simulation.logic<4>
// CHECK-NOT: simulation.continuous.update
