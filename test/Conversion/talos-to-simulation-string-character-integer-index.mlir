// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 6.16.2, 6.16.3: str[j] = x is str.putc(j, x), and str[j]
// read is str.getc(j); both take an int index. Validity is checked on the
// full four-state index before truncation to 32 bits, while known values use
// their low 32 bits sign-extended (10.8), so s[40'h1_0000_0002] is s[2].
//
// module top;
//   string s;
//   logic [39:0] l40;
//   byte c;
//   initial begin
//     s[l40] = "y";
//     c = s[l40];
//   end
// endmodule

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 5 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.variable @s6.l40 <{hierarchical_name = "top.l40", lifetime = 1 : i32, name = "l40", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 7 : i64, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 9 : i64}> {
            talos.sv.statement.list <{node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.s, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.l40", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.l40, semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> attributes {folded_constant = "8'sd121", is_implicit = true, is_signed = true} {
                    talos.sv.expression.string_literal <{constant_value = "y", node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "8'd121", is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.c, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.element_select <{node_id = 21 : i64, semantic_type = !talos.integral<8, true, false, 7 : 0, byte>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.s, semantic_type = !talos.string}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.l40", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.l40, semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[WRITE:.*]] = simulation.packed.flatten %{{.*}} -> !simulation.logic<40>
// CHECK: %[[WRITE_BITS:.*]] = simulation.logic.to_bits %[[WRITE]] : !simulation.logic<40> -> i40
// CHECK: %[[WRITE_KNOWN:.*]] = simulation.logic.compare case_eq %[[WRITE]]
// CHECK: %[[WRITE_INT:.*]] = arith.trunci %[[WRITE_BITS]] : i40 to i32
// CHECK: %[[WRITE_WIDE:.*]] = arith.extsi %[[WRITE_INT]] : i32 to i64
// CHECK: %[[WRITE_INDEX:.*]] = arith.select %[[WRITE_KNOWN]], %[[WRITE_WIDE]], %{{.*}} : i64
// CHECK: simulation.string.putc %{{.*}}, %[[WRITE_INDEX]], %{{.*}}
// CHECK: %[[READ:.*]] = simulation.packed.flatten %{{.*}} -> !simulation.logic<40>
// CHECK: %[[READ_BITS:.*]] = simulation.logic.to_bits %[[READ]] : !simulation.logic<40> -> i40
// CHECK: %[[KNOWN:.*]] = simulation.logic.compare case_eq %[[READ]]
// CHECK: %[[READ_INT:.*]] = arith.trunci %[[READ_BITS]] : i40 to i32
// CHECK: %[[READ_WIDE:.*]] = arith.extsi %[[READ_INT]] : i32 to i64
// CHECK: %[[READ_INDEX:.*]] = arith.select %[[KNOWN]], %[[READ_WIDE]], %{{.*}} : i64
// CHECK: simulation.string.getc %{{.*}}, %[[READ_INDEX]]
