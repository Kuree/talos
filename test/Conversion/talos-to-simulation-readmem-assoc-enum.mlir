// RUN: talos-opt %s --lower-talos-to-sim | FileCheck %s

// Enum-indexed associative memories use the numeric enum values as their
// legal address set. File addresses are narrowed and sign-extended first.

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.transparent_member @s5.NEG <{hierarchical_name = "top.NEG", name = "NEG", node_id = 5 : i64}> {
        }
        talos.sv.symbol.transparent_member @s6.MID <{hierarchical_name = "top.MID", name = "MID", node_id = 6 : i64}> {
        }
        talos.sv.symbol.transparent_member @s7.HIGH <{hierarchical_name = "top.HIGH", name = "HIGH", node_id = 7 : i64}> {
        }
        talos.sv.type.type_alias @s8.key_t <{hierarchical_name = "top.key_t", name = "key_t", node_id = 8 : i64, semantic_type = !talos.enum<"top.key_t", !talos.integral<32, true, false, 31 : 0, int>>}> {
        }
        talos.sv.symbol.transparent_member @s9.A <{hierarchical_name = "top.A", name = "A", node_id = 9 : i64}> {
        }
        talos.sv.symbol.transparent_member @s10.B <{hierarchical_name = "top.B", name = "B", node_id = 10 : i64}> {
        }
        talos.sv.symbol.transparent_member @s11.C <{hierarchical_name = "top.C", name = "C", node_id = 11 : i64}> {
        }
        talos.sv.type.type_alias @s12.value_t <{hierarchical_name = "top.value_t", name = "value_t", node_id = 12 : i64, semantic_type = !talos.enum<"top.value_t", !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.variable @s13.memory <{hierarchical_name = "top.memory", lifetime = 1 : i32, name = "memory", node_id = 13 : i64, semantic_type = !talos.assoc<!talos.enum<"top.key_t", !talos.integral<32, true, false, 31 : 0, int>>, !talos.enum<"top.value_t", !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>, false>}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, readmem_enum_element_values = ["4'b1", "4'b100", "4'b1001"], readmem_enum_key_values = ["-2", "3", "9"], semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "assoc.mem", node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.assoc<!talos.enum<"top.key_t", !talos.integral<32, true, false, 31 : 0, int>>, !talos.enum<"top.value_t", !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>, false>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.memory", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.memory, semantic_type = !talos.assoc<!talos.enum<"top.key_t", !talos.integral<32, true, false, 31 : 0, int>>, !talos.enum<"top.value_t", !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>, false>}> attributes {is_signed = false} {
                }
                talos.sv.expression.empty_argument <{node_id = 20 : i64, semantic_type = !talos.assoc<!talos.enum<"top.key_t", !talos.integral<32, true, false, 31 : 0, int>>, !talos.enum<"top.value_t", !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>, false>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.assoc.create {{.*}}key_kind = #simulation.assoc_key_kind<signed>, key_width = 32
// CHECK: %[[DATA:.*]], %[[KIND:.*]], %[[ADDRESS:.*]] = simulation.file.readmem_token
// CHECK: %[[NARROW:.*]] = arith.trunci %[[ADDRESS]] : i64 to i32
// CHECK: %[[NORMALIZED:.*]] = arith.extsi %[[NARROW]] : i32 to i64
// CHECK: arith.cmpi eq, %[[NORMALIZED]], %{{.*-2.*}} : i64
// CHECK: arith.cmpi eq, %[[NORMALIZED]], %{{.*3.*}} : i64
// CHECK: arith.cmpi eq, %[[NORMALIZED]], %{{.*9.*}} : i64
// CHECK: simulation.logic.compare case_eq %[[DATA]],
// CHECK: cf.cond_br {{.*}}, ^[[WRITE:bb[0-9]+]], ^[[ENUM_ERROR:bb[0-9]+]]
// CHECK: ^[[WRITE]]:
// CHECK: simulation.assoc.write
// CHECK: ^[[ENUM_ERROR]]:
// CHECK: simulation.display
