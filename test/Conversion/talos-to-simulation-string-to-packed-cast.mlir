// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 6.24.3 treats a string as a dynamically sized bit-stream
// source. A cast to a fixed packed target must therefore check the runtime
// string width and issue an error on a mismatch. Clause 6.16's truncation and
// padding rule applies to string literals, not string variables.
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 5 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.d", referenced_symbol = @root::@instance::@body::@d, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = false, is_signed = false} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.s", referenced_symbol = @root::@instance::@body::@s, semantic_type = !talos.string}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %{{.*}}, %{{.*}} = simulation.string.to_packed_exact %{{.*}} : (!simulation.string) -> (i32, i1)
// CHECK: cf.cond_br
// CHECK: bit-stream cast source and destination widths differ
// CHECK-NOT: simulation.string.to_packed %
