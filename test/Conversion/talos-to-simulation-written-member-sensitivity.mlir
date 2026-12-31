// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// NAMES: always_comb {top.s<64+32>}
// NAMES-NEXT: always_comb {top.u<32+32>}
// NAMES-NEXT: always_comb {top.i, top.w<64+32>}

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: always_comb leaves out only what it
// surely writes at a proved address.
//
// Replacing the queue member s.a stores the whole struct back, but writes only
// s.a: the first block still waits on s.k. u.a covers the low half of u.b
// (7.3), so the second block waits on the high half that it reads, and its
// nonblocking write cannot wake it. Under the dynamic index i, w[i].a has no
// proved address, so it excludes nothing: the third block still waits on i and
// w[0].k and suppresses its own stores.
//
//   module top;
//     typedef union { int a; longint b; } U;
//     typedef struct { int a[$]; int k; } S;
//     S s; U u; S w[2]; int i, y, z, x;
//     always_comb begin s.a = '{1}; z = s.k; end
//     always_comb begin u.a <= 1; y = int'(u.b >> 32); end
//     always_comb begin w[i].a = '{1}; x = w[0].k; end
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>
!S = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !queue}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>
!U = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 64, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !long}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s7.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 7 : i64, semantic_type = !S}> {
        }
        talos.sv.symbol.variable @s8.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 8 : i64, semantic_type = !U}> {
        }
        talos.sv.symbol.variable @s9.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 9 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> {
        }
        talos.sv.symbol.variable @s10.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s11.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 11 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s12.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 12 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s13.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 13 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 15 : i64}> {
            talos.sv.statement.list <{node_id = 16 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s21.a, semantic_type = !queue}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !S}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.simple_assignment_pattern <{node_id = 21 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.z, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.member_access <{node_id = 26 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s22.k, semantic_type = !int}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "k", packed_offset = 1 : i64} {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !S}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 28 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 29 : i64}> {
            talos.sv.statement.list <{node_id = 30 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 32 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 33 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17::@s18.a, semantic_type = !int}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "a", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.u, semantic_type = !U}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.y, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !int}> attributes {is_implicit = false, is_signed = true} {
                    talos.sv.expression.binary_op <{node_id = 40 : i64, operator_kind = 24 : i32, semantic_type = !long}> attributes {is_signed = true} {
                      talos.sv.expression.member_access <{node_id = 41 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17::@s19.b, semantic_type = !long}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "b", packed_offset = 0 : i64} {
                        talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.u, semantic_type = !U}> attributes {is_signed = false} {
                        }
                      }
                      talos.sv.expression.integer_literal <{constant_value = "32", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 44 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 45 : i64}> {
            talos.sv.statement.list <{node_id = 46 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 47 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 49 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s21.a, semantic_type = !queue}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 50 : i64, semantic_type = !S}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.w, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.i, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                  }
                  talos.sv.expression.simple_assignment_pattern <{node_id = 53 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 54 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.x, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.member_access <{node_id = 58 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s22.k, semantic_type = !int}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "k", packed_offset = 1 : i64} {
                    talos.sv.expression.element_select <{node_id = 59 : i64, semantic_type = !S}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.w, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !S>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_union_type @s17 <{hierarchical_name = "top", node_id = 62 : i64, semantic_type = !U}> {
          talos.sv.symbol.field @s18.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 63 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.field @s19.b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 64 : i64, semantic_type = !long}> {
          }
        }
        talos.sv.type.unpacked_struct_type @s20 <{hierarchical_name = "top", node_id = 65 : i64, semantic_type = !S}> {
          talos.sv.symbol.field @s21.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 66 : i64, semantic_type = !queue}> {
          }
          talos.sv.symbol.field @s22.k <{bit_offset = 1 : i64, field_index = 1 : i64, hierarchical_name = "top.k", name = "k", node_id = 67 : i64, semantic_type = !int}> {
          }
        }
      }
    }
  }
}


// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[S:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_struct<
// CHECK: %[[UPDATED:[0-9]+]] = simulation.aggregate.insert %{{[0-9]+}} into %{{[0-9]+}}[0]
// CHECK-NEXT: simulation.ref.store %[[UPDATED]] to %[[S]]
// CHECK-NEXT: %[[K:[0-9]+]] = simulation.ref.subelement %[[S]]{{\[\[}}1{{\]\]}}
// CHECK-NEXT: %[[VALUE:[0-9]+]] = simulation.ref.load %[[K]]
// CHECK-NEXT: simulation.ref.store %[[VALUE]] to %{{arg[0-9]+}}
// CHECK-NEXT: simulation.suspend.change %[[K]] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[U:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_union<
// CHECK: %[[A:[0-9]+]] = simulation.ref.subelement %[[U]]{{\[\[}}0{{\]\]}}
// CHECK: simulation.nba.enqueue %{{.+}} to %[[A]]
// CHECK: %[[B:[0-9]+]] = simulation.ref.subelement %[[U]]{{\[\[}}1{{\]\]}}
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}}
// CHECK-NEXT: %[[HIGH:[0-9]+]] = simulation.ref.extract %[[B]] from 32
// CHECK-NEXT: simulation.suspend.change %[[HIGH]] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[W:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<
// CHECK: %{{[0-9]+}} = simulation.ref.load %[[I:arg[0-9]+]] : !simulation.ref<i32>
// CHECK-NEXT: arith.extsi
// CHECK-NEXT: simulation.ref.array_element %[[W]][
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{[0-9]+}}
// CHECK-NEXT: %[[WK:[0-9]+]] = simulation.ref.subelement %[[W]]{{\[\[}}0, 1{{\]\]}}
// CHECK-NEXT: simulation.ref.load
// CHECK-NEXT: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}}
// CHECK-NEXT: simulation.suspend.any %[[I]], %[[WK]] edges [0, 0] to {{.*}}schedule.procedural_event_wait
