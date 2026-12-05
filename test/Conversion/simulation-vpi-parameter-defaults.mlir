// RUN: timeout 600 talos-opt %s '--lower-talos-to-sim=vpi=read' | FileCheck %s

// CHECK: simulation.vpi_definition_member.decl @[[R:[^ ]+]] of @[[DEF:[^ ]+]] type 41 ordinal 0 name "R" <{has_original_default}>
// CHECK: simulation.vpi_definition_specialization.decl @[[S0:[^ ]+]] of @[[DEF]]
// CHECK: simulation.vpi_definition_member.specialize @[[S0]] member @[[R]] type <kind = real
// CHECK-SAME: 4.500000e+00 : f64
// CHECK: simulation.vpi_definition_specialization.decl @[[S1:[^ ]+]] of @[[DEF]]
// CHECK: simulation.vpi_definition_member.specialize @[[S1]] member @[[R]] type <kind = real
// CHECK-SAME: 2.500000e+00 : f64
// CHECK: simulation.vpi_expression.decl @[[DEFAULT:[^ ]+]]
// CHECK-SAME: type 7 owned_by <kind = symbol, symbol = @[[R]]>
// CHECK-SAME: 2.500000e+00 : f64
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[R]]>
// CHECK-SAME: to <kind = symbol, symbol = @[[DEFAULT]]>

!real = !talos.real

module {
  talos.sv.symbol.definition @leaf <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @a <{node_id = 3 : i64, hierarchical_name = "a", is_uninstantiated = false, name = "a", referenced_path = "leaf", referenced_symbol = @leaf}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "a", name = "leaf"}> {
        talos.sv.symbol.parameter @R <{node_id = 5 : i64, hierarchical_name = "a.R", name = "R", constant_value = "4.5", semantic_type = !real}> {
          talos.sv.source.value_default <{node_id = 6 : i64}> {
            talos.sv.expression.real_literal <{node_id = 7 : i64, constant_value = "2.5", semantic_type = !real}> attributes {is_signed = false, real_literal_spelling = "2.5"} {}
          }
        }
      }
    }
    talos.sv.symbol.instance @b <{node_id = 8 : i64, hierarchical_name = "b", is_uninstantiated = false, name = "b", referenced_path = "leaf", referenced_symbol = @leaf}> {
      talos.sv.symbol.instance_body @body <{node_id = 9 : i64, hierarchical_name = "b", name = "leaf"}> {
        talos.sv.symbol.parameter @R <{node_id = 10 : i64, hierarchical_name = "b.R", name = "R", constant_value = "2.5", semantic_type = !real}> {
          talos.sv.source.value_default <{node_id = 11 : i64}> {
            talos.sv.expression.real_literal <{node_id = 12 : i64, constant_value = "2.5", semantic_type = !real}> attributes {is_signed = false, real_literal_spelling = "2.5"} {}
          }
        }
      }
    }
  }
}
