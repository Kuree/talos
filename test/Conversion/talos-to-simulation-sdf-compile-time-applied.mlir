// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.sdf_applied <{definition_kind = 0 : i32, hierarchical_name = "sdf_applied", name = "sdf_applied", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.sdf_applied <{hierarchical_name = "sdf_applied", is_uninstantiated = false, name = "sdf_applied", node_id = 3 : i64, referenced_path = "sdf_applied", referenced_symbol = @s0.sdf_applied}> {
      talos.sv.symbol.instance_body @s4.sdf_applied <{hierarchical_name = "sdf_applied", name = "sdf_applied", node_id = 4 : i64}> {
        talos.sv.symbol.procedural_block @s5 <{hierarchical_name = "sdf_applied", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 7 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.sdf_applied", system_scope_path = "sdf_applied", system_scope_symbol = @s1.$root::@s3.sdf_applied::@s4.sdf_applied}> attributes {talos.sdf_compile_time_applied} {
            }
          }
        }
      }
    }
  }
}

// CHECK: module {
// CHECK: simulation.vpi_call.decl {{.*}}name "$sdf_annotate"
// CHECK-NOT: callee_name = "$sdf_annotate"
// CHECK-NOT: talos.sdf
// CHECK-NOT: sdf.table
// CHECK-NOT: sdf.reader
