// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 5.9 makes a string literal's value exactly the characters it
// encloses, so a parameter's frozen spelling is taken as written: the padding
// around `"  a  "` is part of the value.
//
// 6.18 and 10.9.1 also allow a parameter to be an unpacked array of strings.
// Its elaborated spelling quotes each element, so a comma inside one is not an
// element separator -- `["x,y","z"]` is the two-element array the source
// wrote, not a three-element one.

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.parameter @s5.PAD <{constant_value = "  a  ", hierarchical_name = "t.PAD", name = "PAD", node_id = 5 : i64, semantic_type = !talos.string}> {
          talos.sv.expression.conversion <{node_id = 6 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
            talos.sv.expression.string_literal <{constant_value = "  a  ", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "40'h2020612020", is_signed = false} {
            }
          }
        }
        talos.sv.symbol.parameter @s6.REGS <{constant_value = "[\22x,y\22,\22z\22]", hierarchical_name = "t.REGS", name = "REGS", node_id = 8 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.string>}> {
          talos.sv.expression.simple_assignment_pattern <{node_id = 9 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.string>}> attributes {is_signed = false} {
            talos.sv.expression.conversion <{node_id = 10 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "x,y", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "24'd7875705", is_signed = false} {
              }
            }
            talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "z", node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "8'd122", is_signed = false} {
              }
            }
          }
        }
        talos.sv.symbol.variable @s7.s <{hierarchical_name = "t.s", lifetime = 1 : i32, name = "s", node_id = 14 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "t", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 16 : i64}> {
            talos.sv.statement.list <{node_id = 17 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "t.s", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.s, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "t.PAD", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.PAD, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "t.s", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.s, semantic_type = !talos.string}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.element_select <{node_id = 25 : i64, semantic_type = !talos.string}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.REGS", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.REGS, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.string>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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
// CHECK: simulation.string.literal "  a  "
// CHECK: simulation.string.literal "x,y"
// CHECK: simulation.string.literal "z"
// Splitting on the comma would leave `"x` and `y"` and one element too many.
// CHECK-NOT: simulation.string.literal "y
