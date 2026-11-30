// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' --emit-bytecode -o /dev/null

!bit = !talos.integral<1, false, true, 0 : 0, logic>
!word = !talos.ranged_packed_array<0 : 0 x !bit>
!outside = !talos.ranged_packed_array<0 : 1 x !bit>

module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @value <{hierarchical_name = "top.value", lifetime = 1 : i32, name = "value", node_id = 4 : i64, semantic_type = !word}> {
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 6 : i64}> {
            talos.sv.expression.binary_op <{node_id = 7 : i64, operator_kind = 14 : i32, semantic_type = !bit}> attributes {folded_constant = "1'b0", is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 8 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 9 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 11 : i64, semantic_type = !outside}> attributes {is_signed = false} {
                talos.sv.expression.range_select <{node_id = 12 : i64, selection_kind = 0 : i32, semantic_type = !outside}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.value", referenced_symbol = @root::@instance::@body::@value, semantic_type = !word}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 16 : i64, semantic_type = !outside}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.func
// CHECK-NOT: simulation.nba
