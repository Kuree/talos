// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 6.16: "A string variable shall not contain the special
// character "\0"." The zero byte is dropped when the literal is converted to
// the string type, which is also what the packed-to-string runtime conversion
// does.
//
// The same literal assigned to a packed variable keeps its zero byte, because
// 5.9 makes string literals behave like packed arrays there. Both assignments
// below come from the identical literal, so they pin the two halves apart.
module {
  talos.sv.symbol.definition @s0.string_literal_nul <{definition_kind = 0 : i32, hierarchical_name = "string_literal_nul", name = "string_literal_nul", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.string_literal_nul <{hierarchical_name = "string_literal_nul", is_uninstantiated = false, name = "string_literal_nul", node_id = 3 : i64, referenced_path = "string_literal_nul", referenced_symbol = @s0.string_literal_nul}> {
      talos.sv.symbol.instance_body @s4.string_literal_nul <{hierarchical_name = "string_literal_nul", name = "string_literal_nul", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.text <{hierarchical_name = "string_literal_nul.text", lifetime = 1 : i32, name = "text", node_id = 5 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.variable @s6.packed_bits <{hierarchical_name = "string_literal_nul.packed_bits", lifetime = 1 : i32, name = "packed_bits", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "string_literal_nul", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "string_literal_nul.text", referenced_symbol = @s1.$root::@s3.string_literal_nul::@s4.string_literal_nul::@s5.text, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "A\00B", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "string_literal_nul.packed_bits", referenced_symbol = @s1.$root::@s3.string_literal_nul::@s4.string_literal_nul::@s6.packed_bits, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {folded_constant = "24'd4259906", is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "A\00B", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "24'd4259906", is_signed = false} {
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

// CHECK-LABEL: simulation.func private @unit_0

// 4259906 is 0x410042: the packed value keeps the zero byte.
// CHECK: simulation.logic.constant 4259906 : i24, 0 : i24

// The string variable does not.
// CHECK: simulation.string.literal "AB"
// CHECK-NOT: simulation.string.literal "A\00B"
