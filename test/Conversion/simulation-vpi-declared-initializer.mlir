// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

!int = !talos.integral<32, true, false, 31 : 0, int>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64, hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "top", name = "Top"}> {
        talos.sv.symbol.variable @count <{node_id = 5 : i64, hierarchical_name = "top.count", name = "count", lifetime = 1 : i32, semantic_type = !int}> {
          talos.sv.expression.integer_literal <{node_id = 6 : i64, constant_value = "42", semantic_type = !int}> attributes {is_signed = true} {}
        }
      }
    }
  }
}

// CHECK: simulation.storage.decl [[ID:[0-9]+]] {{.*}} hierarchy "top.count"
// CHECK-SAME: vpi_type = #simulation.vpi_type<kind = int, isSigned = true
// CHECK: simulation.vpi_expression.decl @[[INIT:[^ ]+]] {{.*}} owned_by <kind = storage, id = [[ID]] : i64> selector 102 handle
// CHECK-SAME: immutable_value = #simulation.frozen_constant<value = [42 : i32, 0 : i32], isSigned = true>
// CHECK: simulation.vpi_relation.decl <kind = storage, id = [[ID]] : i64> selector 102 handle ordinal 0 to <kind = symbol, symbol = @[[INIT]]>
