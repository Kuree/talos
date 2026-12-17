// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   typedef struct { int k = 5; logic [3:0] u; } S;
//   S a[2], s, d[]; int idx, r; logic [3:0] u;
//   initial r = a[idx].k;
//   initial u = a[idx].u;
//   initial s = a[idx];
//   initial r = d[idx].k;
//
// IEEE 1800-2023 Table 7-1: a member of an array element that does not exist
// reads as the initial value its declaration gives. A member declared without
// one needs no choice: the read itself yields its default.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-DAG: %[[FIVE:.*]] = arith.constant 5 : i32
// CHECK-DAG: %[[LOW:.*]] = arith.constant 0 : i65
// CHECK-DAG: %[[HIGH:.*]] = arith.constant 1 : i65
// CHECK: %[[INDEX:.*]] = arith.extsi
// CHECK: %[[ELEMENT:.*]] = simulation.ref.array_element %arg1[%[[INDEX]]]
// CHECK: %[[MEMBER:.*]] = simulation.ref.subelement %[[ELEMENT]][
// CHECK-SAME: 0
// CHECK: %[[LOADED:.*]] = simulation.ref.load %[[MEMBER]]
// CHECK-DAG: %[[ABOVE:.*]] = arith.cmpi sge, %[[INDEX]], %[[LOW]]
// CHECK-DAG: %[[BELOW:.*]] = arith.cmpi sle, %[[INDEX]], %[[HIGH]]
// CHECK: %[[EXISTS:.*]] = arith.andi %[[ABOVE]], %[[BELOW]]
// CHECK: %[[READ:.*]] = arith.select %[[EXISTS]], %[[LOADED]], %[[FIVE]] : i32
// CHECK: simulation.ref.store %[[READ]] to

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.ref.array_element %arg1
// CHECK-NOT: arith.select
// CHECK: simulation.return

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[WHOLE:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<!simulation.unpacked_struct
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default
// CHECK: %[[CHOSEN:.*]] = arith.select %{{.*}}, %[[WHOLE]], %[[DEFAULT]]
// CHECK: simulation.ref.store %[[CHOSEN]] to

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: %[[INIT:.*]] = arith.constant 5 : i32
// CHECK: %[[ARRAY:.*]] = simulation.ref.load %arg1
// CHECK: %[[POSITION:.*]] = arith.extsi
// CHECK: %[[ENTRY:.*]] = simulation.container.read %[[ARRAY]], %[[POSITION]]
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[ARRAY]]
// CHECK: %[[PRESENT:.*]] = arith.cmpi ult, %[[POSITION]], %[[SIZE]]
// CHECK: %[[FIELD:.*]] = simulation.aggregate.extract %[[ENTRY]][0]
// CHECK: arith.select %[[PRESENT]], %[[FIELD]], %[[INIT]] : i32

!int = !talos.integral<32, true, false, 31 : 0, int>
!nibble = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!S = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 36, 36, 0, [{initializer = "5", name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !nibble}]>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.S <{hierarchical_name = "top.S", name = "S", node_id = 5 : i64, semantic_type = !S}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> {
        }
        talos.sv.symbol.variable @s7.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 7 : i64, semantic_type = !S}> attributes {talos.aggregate_member_initializer_ordinals = array<i64: 0>} {
          talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.variable @s8.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 9 : i64, semantic_type = !talos.dynarray<!S>}> {
        }
        talos.sv.symbol.variable @s9.idx <{hierarchical_name = "top.idx", lifetime = 1 : i32, name = "idx", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s10.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 11 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s11.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 12 : i64, semantic_type = !nibble}> {
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.r, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.member_access <{node_id = 17 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16::@s17.k, semantic_type = !int}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "k", packed_offset = 0 : i64} {
                talos.sv.expression.element_select <{node_id = 18 : i64, semantic_type = !S}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.idx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.idx, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.u, semantic_type = !nibble}> attributes {is_signed = false} {
              }
              talos.sv.expression.member_access <{node_id = 25 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16::@s18.u, semantic_type = !nibble}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "u", packed_offset = 32 : i64} {
                talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !S}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.idx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.idx, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 29 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !S}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !S}> attributes {is_signed = false} {
              }
              talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !S}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.idx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.idx, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 36 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.r, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.member_access <{node_id = 40 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16::@s17.k, semantic_type = !int}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "k", packed_offset = 0 : i64} {
                talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !S}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d, semantic_type = !talos.dynarray<!S>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.idx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.idx, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s16 <{hierarchical_name = "top", node_id = 44 : i64, semantic_type = !S}> {
          talos.sv.symbol.field @s17.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 45 : i64, semantic_type = !int}> {
            talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !int}> attributes {is_signed = true} {
            }
          }
          talos.sv.symbol.field @s18.u <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.u", name = "u", node_id = 47 : i64, semantic_type = !nibble}> {
          }
        }
      }
    }
  }
}
