// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top;
//   typedef struct { real r; int k; } rec; rec q[$]; real x; int y;
//   initial begin q[0].r = x; q[0].k = y; end
// endmodule
// IEEE 1800-2023 6.12, 9.4.2, 11.4.5: a direct write to a real member of an
// aggregate element passes whether the assigned real is NaN; writing a
// non-real member uses a plain container write without `renewed`.

// CHECK: %[[X:.+]] = simulation.ref.load %{{.+}} : !simulation.ref<f64> -> f64
// CHECK: %[[NAN:.+]] = arith.cmpf une, %[[X]], %[[X]] : f64
// CHECK: simulation.container.write %{{.+}}, %{{.+}}, %{{.+}}, %[[NAN]] <{owned}>
// CHECK: simulation.container.write %{{.+}}, %{{.+}}, %{{.+}} <{owned}> : (!simulation.queue<{{.+}}>, i64, {{.+}}) -> ()

!int = !talos.integral<32, true, false, 31 : 0, int>
!rec = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "r", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.rec <{hierarchical_name = "top.rec", name = "rec", node_id = 5 : i64, semantic_type = !rec}> {}
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.queue<!rec, 0>}> {}
        talos.sv.symbol.variable @s7.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 7 : i64, semantic_type = !talos.real}> {}
        talos.sv.symbol.variable @s8.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 14 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10::@s11.r, semantic_type = !talos.real}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "r", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !rec}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !talos.queue<!rec, 0>}> attributes {is_signed = false} {}
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.x, semantic_type = !talos.real}> attributes {is_signed = false} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 21 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10::@s12.k, semantic_type = !int}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "k", packed_offset = 64 : i64} {
                    talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !rec}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !talos.queue<!rec, 0>}> attributes {is_signed = false} {}
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 24 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.y, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s10 <{hierarchical_name = "top", node_id = 26 : i64, semantic_type = !rec}> {
          talos.sv.symbol.field @s11.r <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.r", name = "r", node_id = 27 : i64, semantic_type = !talos.real}> {}
          talos.sv.symbol.field @s12.k <{bit_offset = 64 : i64, field_index = 1 : i64, hierarchical_name = "top.k", name = "k", node_id = 28 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
}
