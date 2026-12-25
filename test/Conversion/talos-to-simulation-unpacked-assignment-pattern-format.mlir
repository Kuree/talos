// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 21.2.1.7: %p prints an unpacked aggregate as an assignment
// pattern, traversing it until a singular element is reached -- structures
// with named elements, arrays without, and strings in quotes. The shape is
// static, so the punctuation becomes a format string and only the singular
// elements are passed as arguments.
module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.entry_t <{hierarchical_name = "m.entry_t", name = "entry_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 5, 4, 0, [{name = "label", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.string}, {name = "code", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>}> {
        }
        talos.sv.symbol.variable @s6.entries <{hierarchical_name = "m.entries", lifetime = 1 : i32, name = "entries", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 5, 4, 0, [{name = "label", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.string}, {name = "code", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "m", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> {
              talos.sv.expression.string_literal <{constant_value = "%p", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
              }
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "m.entries", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.entries, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.source_aggregate<"m", false, false, false, false, false, false, 0, 5, 4, 0, [{name = "label", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.string}, {name = "code", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>>}> {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[FORMAT:.*]] = simulation.bytes.constant "'{'{label:%p, code:%p}, '{label:%p, code:%p}}"
// CHECK: simulation.string.output_format %{{.*}}(%[[FORMAT]], %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}) radix = <decimal> flags = [32, 136, 0, 136, 0]
