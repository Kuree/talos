// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   typedef struct { int k; event e; } item_t;
//   item_t items[int];
//   initial items[7].k = 2;
//
// IEEE 1800-2023 7.8.7, 6.17: a write to one member of an entry that does not
// exist allocates the entry, whose event is a new one. A read of the entry
// would give a null event, so it is read only if it exists or the array has a
// user-specified default, which the entry then starts from (7.9.11).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[ITEMS:.*]] = simulation.ref.load %arg1
// CHECK: %[[EMPTY:.*]] = simulation.managed.is_null %[[ITEMS]]
// CHECK: cf.cond_br %[[EMPTY]], ^[[ALLOCATE:bb[0-9]+]], ^[[LOOKUP:bb[0-9]+]]
// CHECK: ^[[ALLOCATE]]:
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default
// CHECK-NEXT: %[[NEW:.*]] = simulation.aggregate.create_events %[[DEFAULT]]
// CHECK: cf.br ^[[WRITE:bb[0-9]+]](%[[NEW]] :
// CHECK: ^[[LOOKUP]]:
// CHECK: %[[EXISTS:.*]] = simulation.assoc.exists %[[ITEMS]]
// CHECK: %[[SPECIFIED:.*]] = simulation.assoc.has_default %[[ITEMS]]
// CHECK: %[[READABLE:.*]] = arith.ori %[[EXISTS]], %[[SPECIFIED]] : i1
// CHECK: cf.cond_br %[[READABLE]], ^[[READ:bb[0-9]+]], ^[[ALLOCATE]]
// CHECK: ^[[READ]]:
// CHECK: %[[STORED:.*]] = simulation.assoc.read %[[ITEMS]]
// CHECK: cf.br ^[[WRITE]](%[[STORED]] :

!int = !talos.integral<32, true, false, 31 : 0, int>
!item_t = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "e", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.event}]>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.item_t <{hierarchical_name = "top.item_t", name = "item_t", node_id = 5 : i64, semantic_type = !item_t}> {
        }
        talos.sv.symbol.variable @s6.items <{hierarchical_name = "top.items", lifetime = 1 : i32, name = "items", node_id = 6 : i64, semantic_type = !talos.assoc<!int, !item_t, false>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 10 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8::@s9.k, semantic_type = !int}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "k", packed_offset = 0 : i64} {
                talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !item_t}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.items", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.items, semantic_type = !talos.assoc<!int, !item_t, false>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s8 <{hierarchical_name = "top", node_id = 15 : i64, semantic_type = !item_t}> {
          talos.sv.symbol.field @s9.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 16 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.field @s10.e <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.e", name = "e", node_id = 17 : i64, semantic_type = !talos.event}> {
          }
        }
      }
    }
  }
}
