// RUN: talos-opt %s --lower-talos-to-sim='opt-level=0' | FileCheck %s

// A bit-select of a packed struct drives only the selected bit.
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!pair = !talos.source_aggregate<"$unit", true, false, false, false, true, false, 2, 2, 2, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !bit},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !logic}]>

module attributes {
  coverage.language_version = 2023 : i32,
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.net_views <{definition_kind = 0 : i32, hierarchical_name = "net_views", name = "net_views", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.net_views <{hierarchical_name = "net_views", is_uninstantiated = false, name = "net_views", node_id = 3 : i64, referenced_path = "net_views", referenced_symbol = @s0.net_views}> {
      talos.sv.symbol.instance_body @s4.net_views <{hierarchical_name = "net_views", name = "net_views", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "net_views", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.net @s5.chain <{hierarchical_name = "net_views.chain", is_implicit = false, name = "chain", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !pair}> {
        }
        talos.sv.symbol.continuous_assign @s6 <{hierarchical_name = "net_views", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !logic}> attributes {is_signed = false} {
            talos.sv.expression.element_select <{node_id = 8 : i64, semantic_type = !logic}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "net_views.chain", referenced_symbol = @s1.$root::@s3.net_views::@s4.net_views::@s5.chain, semantic_type = !pair}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !logic}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !bit>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.driver.decl {{.*}}driven_low = 1 : i64, driven_width = 1 : i64
