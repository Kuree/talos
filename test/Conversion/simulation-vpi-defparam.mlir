// RUN: timeout 600 talos-opt %s '--lower-talos-to-sim=vpi=read' | FileCheck %s

// CHECK: simulation.vpi_object.anchor @[[TOP:[^ ]+]] {{.*}} in [[TOP_SCOPE:[0-9]+]] {{.*}} hierarchy "top"
// CHECK: simulation.vpi_object.anchor @{{[^ ]+}} {{.*}} in [[CHILD:[0-9]+]] parent @[[TOP]] {{.*}} hierarchy "top.u"
// CHECK: simulation.vpi_object.anchor @[[DEF:[^ ]+]] {{.*}} type 10 in [[TOP_SCOPE]] parent @[[TOP]]
// CHECK: simulation.vpi_definition_member.decl @[[P:[^ ]+]] {{.*}} type 41 ordinal 0 name "P"
// CHECK: simulation.vpi_definition_member.specialize {{.*}} member @[[P]]
// CHECK-SAME: value = [3 : i4, 0 : i4]
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[DEF]]> selector 77 handle ordinal 0 to <kind = definition_member, id = [[CHILD]] : i64, symbol = @[[P]]>
// CHECK: simulation.vpi_expression.decl @[[RHS:[^ ]+]] {{.*}} type 7 in [[TOP_SCOPE]] owned_by <kind = symbol, symbol = @[[DEF]]>
// CHECK-SAME: value = [19 : i32, 0 : i32]
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[DEF]]> selector 82 handle ordinal 0 to <kind = symbol, symbol = @[[RHS]]>

!int = !talos.integral<32, true, false, 31 : 0, int>
!packed = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>

module {
  talos.sv.symbol.definition @top_def <{node_id = 0 : i64, definition_kind = 0 : i32, hierarchical_name = "top", name = "top"}> {}
  talos.sv.symbol.definition @leaf_def <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64, hierarchical_name = "top", is_uninstantiated = false, name = "top", referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "top", name = "top"}> {
        talos.sv.symbol.instance @u <{node_id = 5 : i64, hierarchical_name = "top.u", is_uninstantiated = false, name = "u", referenced_path = "leaf", referenced_symbol = @leaf_def}> {
          talos.sv.symbol.instance_body @body <{node_id = 6 : i64, hierarchical_name = "top.u", name = "leaf"}> {
            talos.sv.symbol.parameter @P <{node_id = 7 : i64, hierarchical_name = "top.u.P", name = "P", constant_value = "4'd3", semantic_type = !packed, has_explicit_range}> {}
          }
        }
        talos.sv.symbol.def_param @assignment <{node_id = 8 : i64, hierarchical_name = "top", target = @root::@top::@body::@u::@body::@P}> {
          talos.sv.expression.integer_literal <{node_id = 9 : i64, constant_value = "19", semantic_type = !int}> attributes {is_signed = true} {}
        }
      }
    }
  }
}
