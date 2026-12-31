// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

// A foreach variable and a static variable of another unnamed block have the
// same path. VPI lists both: each foreach variable is automatic (IEEE 1800-2023
// 12.7.3), so the storage is not its own.
//   initial begin
//     begin int i; end
//     foreach (a[i]);
//   end

// CHECK: simulation.storage.decl 1 {{.*}} static hierarchy "top.i" debug "i"
// CHECK: simulation.vpi_static_local.bind 1 in
// CHECK: simulation.vpi_local.decl @[[I:.*]] id 1 in {{.*}} hierarchy "top.i" debug "i" : i32
// CHECK: simulation.vpi_foreach.decl {{.*}} indices [@[[I]]]

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!array = !talos.ranged_unpacked_array<0 : 1 x !int>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "top", referenced_symbol = @def, node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", name = "a", lifetime = 1 : i32, semantic_type = !array, node_id = 4 : i64}> {}
        talos.sv.symbol.statement_block @block <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 5 : i64}> {
          talos.sv.symbol.variable @i <{hierarchical_name = "top.i", name = "i", lifetime = 1 : i32, semantic_type = !int, node_id = 6 : i64}> {}
        }
        talos.sv.symbol.statement_block @loop <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 7 : i64}> {
          talos.sv.symbol.iterator @i <{array_type = !array, hierarchical_name = "top.i", index_method_name = "", is_const, name = "i", semantic_type = !int, node_id = 8 : i64}> {}
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", procedure_kind = 0 : i32, node_id = 9 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.block <{block_symbol = @root::@top::@body::@block, block_path = "top", node_id = 12 : i64}> {
                talos.sv.statement.variable_declaration <{referenced_path = "top.i", referenced_symbol = @root::@top::@body::@block::@i, node_id = 13 : i64}> {}
              }
              talos.sv.statement.block <{block_symbol = @root::@top::@body::@loop, block_path = "top", is_implicit_loop_scope, node_id = 14 : i64}> {
                talos.sv.statement.foreach_loop <{loop_dimensions = [{has_static_range = true, left = 0 : i64, right = 1 : i64, has_iterator = true, iterator_path = "top.i", iterator_symbol = @root::@top::@body::@loop::@i, iterator_type = !int}], node_id = 15 : i64}> {
                  talos.sv.expression.named_value <{referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !array, node_id = 16 : i64}> {}
                  talos.sv.statement.empty <{node_id = 17 : i64}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
