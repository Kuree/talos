// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.8.7: an associative array entry that does not exist is
// allocated when it is the target of an assignment. An element written in a
// queue or dynamic array held in such an entry is written in an empty array
// (aq["x"] holds '{5} after the first statement). An index past the end of
// the empty dynamic array writes nothing (7.4.6), but ad["y"] still exists
// after the second statement, holding the empty array; so does add["z"]
// after the third, through the dynamic array it holds.
//
//   module top;
//     int aq[string][$]; int ad[string][]; int add[string][][];
//     initial begin
//       aq["x"][0] = 5;
//       ad["y"][1] = 6;
//       add["z"][0][0] = 7;
//     end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.assoc.read
// CHECK: ^bb{{[0-9]+}}(%[[E:[0-9]+]]: !simulation.queue<i32, 0>):
// CHECK-NEXT: %[[ENULL:[0-9]+]] = simulation.managed.is_null %[[E]]
// CHECK: simulation.assoc.has_default
// CHECK: ^bb{{[0-9]+}}(%[[EDEF:[0-9]+]]: i1):
// CHECK-NEXT: cf.cond_br %[[ENULL]], ^[[CREATE:bb[0-9]+]], ^[[HAVE:bb[0-9]+]](%[[E]] :
// CHECK: ^[[CREATE]]:
// CHECK: simulation.container.create
// CHECK: ^[[HAVE]](%[[Q:[0-9]+]]: !simulation.queue<i32, 0>):
// CHECK-NEXT: cf.cond_br %[[EDEF]], ^[[CLONE:bb[0-9]+]], ^[[INPLACE:bb[0-9]+]]
// CHECK: ^[[PUBLISH:bb[0-9]+]](%[[QPUB:[0-9]+]]: !simulation.queue<i32, 0>):
// CHECK: ^[[CLONE]]:
// CHECK-NEXT: %[[QCLONE:[0-9]+]] = simulation.container.clone %[[Q]]
// CHECK: simulation.container.write %[[QCLONE]],
// CHECK: ^[[INPLACE]]:
// CHECK: simulation.container.write %[[Q]],
// CHECK-NEXT: cf.cond_br %[[ENULL]], ^[[PUBLISH]](%[[Q]] :
// CHECK: simulation.assoc.write %{{.+}}, %{{.+}}, %[[QPUB]]

// CHECK: simulation.assoc.read
// CHECK: ^bb{{[0-9]+}}(%[[F:[0-9]+]]: !simulation.dynamic_array<i32>):
// CHECK-NEXT: %[[FNULL:[0-9]+]] = simulation.managed.is_null %[[F]]
// CHECK: ^bb{{[0-9]+}}(%[[D:[0-9]+]]: !simulation.dynamic_array<i32>):
// CHECK: cf.cond_br %{{.+}}, ^[[INRANGE:bb[0-9]+]], ^[[IGNORED:bb[0-9]+]]
// CHECK: ^[[DPUB:bb[0-9]+]](%[[DP:[0-9]+]]: !simulation.dynamic_array<i32>):
// CHECK: ^[[IGNORED]]:
// CHECK-NEXT: cf.cond_br %{{.+}}, ^[[ALLOCATE:bb[0-9]+]], ^bb
// CHECK: ^[[ALLOCATE]]:
// CHECK-NEXT: cf.cond_br %{{.+}}, ^bb{{[0-9]+}}, ^[[DPUB]](%[[D]] :
// CHECK: simulation.assoc.write %{{.+}}, %{{.+}}, %[[DP]]

// CHECK: simulation.container.read
// CHECK-NEXT: %[[INULL:[0-9]+]] = simulation.managed.is_null
// CHECK: ^bb{{[0-9]+}}(%[[INNER:[0-9]+]]: !simulation.dynamic_array<i32>):
// CHECK: cf.cond_br %{{.+}}, ^{{bb[0-9]+}}, ^[[IIGNORED:bb[0-9]+]]
// CHECK: ^[[IPUB:bb[0-9]+]](%{{.+}}: !simulation.dynamic_array<i32>):
// CHECK: ^[[IIGNORED]]:
// CHECK-NEXT: cf.cond_br %{{.+}}, ^[[IALLOCATE:bb[0-9]+]], ^bb
// CHECK: ^[[IALLOCATE]]:
// CHECK-NEXT: cf.cond_br %{{.+}}, ^bb{{[0-9]+}}, ^[[IPUB]](%[[INNER]] :
// CHECK: ^bb{{[0-9]+}}(%[[OUTER:[0-9]+]]: !simulation.dynamic_array<!simulation.dynamic_array<i32>>):
// CHECK-NEXT: %[[ONULL:[0-9]+]] = simulation.managed.is_null %[[OUTER]]
// CHECK: ^bb{{[0-9]+}}(%[[OD:[0-9]+]]: !simulation.dynamic_array<!simulation.dynamic_array<i32>>):
// CHECK: cf.cond_br %{{.+}}, ^{{bb[0-9]+}}, ^[[OIGNORED:bb[0-9]+]]
// CHECK: ^[[OPUB:bb[0-9]+]](%[[OP:[0-9]+]]: !simulation.dynamic_array<!simulation.dynamic_array<i32>>):
// CHECK: ^[[OIGNORED]]:
// CHECK-NEXT: cf.cond_br %{{.+}}, ^[[OALLOCATE:bb[0-9]+]], ^bb
// CHECK: ^[[OALLOCATE]]:
// CHECK-NEXT: cf.cond_br %{{.+}}, ^bb{{[0-9]+}}, ^[[OPUB]](%[[OD]] :
// CHECK: simulation.assoc.write %{{.+}}, %{{.+}}, %[[OP]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.aq <{hierarchical_name = "top.aq", lifetime = 1 : i32, name = "aq", node_id = 5 : i64, semantic_type = !talos.assoc<!talos.string, !queue, false>}> {
        }
        talos.sv.symbol.variable @s6.ad <{hierarchical_name = "top.ad", lifetime = 1 : i32, name = "ad", node_id = 6 : i64, semantic_type = !talos.assoc<!talos.string, !talos.dynarray<!int>, false>}> {
        }
        talos.sv.symbol.variable @s7.add <{hierarchical_name = "top.add", lifetime = 1 : i32, name = "add", node_id = 7 : i64, semantic_type = !talos.assoc<!talos.string, !talos.dynarray<!talos.dynarray<!int>>, false>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 9 : i64}> {
            talos.sv.statement.list <{node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.aq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.aq, semantic_type = !talos.assoc<!talos.string, !queue, false>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.string}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "x", node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                        }
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !talos.dynarray<!int>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.ad", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.ad, semantic_type = !talos.assoc<!talos.string, !talos.dynarray<!int>, false>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.conversion <{node_id = 25 : i64, semantic_type = !talos.string}> attributes {is_implicit = true, is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "y", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                        }
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 31 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 32 : i64, semantic_type = !talos.dynarray<!int>}> attributes {is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !talos.dynarray<!talos.dynarray<!int>>}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.add", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.add, semantic_type = !talos.assoc<!talos.string, !talos.dynarray<!talos.dynarray<!int>>, false>}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.conversion <{node_id = 35 : i64, semantic_type = !talos.string}> attributes {is_implicit = true, is_signed = false} {
                          talos.sv.expression.string_literal <{constant_value = "z", node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                          }
                        }
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 38 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !int}> attributes {is_signed = true} {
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

