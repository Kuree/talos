// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.10.3, 13.5.2: writing an element of a nested queue
// mutates the existing inner queue in place without cloning it, so active
// references to its elements remain bound to the same storage. Updating a
// scalar member of a struct held in a queue publishes the rebuilt struct with
// `owned` so untouched sibling containers inside the struct keep their
// identity.
//
//   module top;
//     typedef struct { int a[$]; int x; } rec_t;
//     int q[$][$];
//     rec_t rq[$];
//     initial begin
//       q[0][1] = 7;
//       rq[0].x = 99;
//     end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[Q:.*]] = simulation.ref.load %arg1
// CHECK: %[[INNER:.*]] = simulation.container.read %[[Q]], %{{.*}} : (!simulation.queue<!simulation.queue<i32, 0>, 0>, i64) -> !simulation.queue<i32, 0>
// CHECK: %[[IS_NULL:.*]] = simulation.managed.is_null %[[INNER]]
// CHECK-NOT: simulation.container.clone
// CHECK: ^bb{{[0-9]+}}(%[[TARGET:[^:]+]]: !simulation.queue<i32, 0>):
// CHECK: simulation.container.write %[[TARGET]], %{{.*}}, %{{.*}} : (!simulation.queue<i32, 0>, i64, i32) -> ()
// CHECK-NEXT: cf.cond_br %[[IS_NULL]], ^[[PUB:bb[0-9]+]](%[[TARGET]] :
// CHECK: ^[[PUB]](%[[PUB_VAL:[^:]+]]: !simulation.queue<i32, 0>):
// CHECK: %[[RQ:.*]] = simulation.ref.load %arg2
// CHECK: %[[REC:.*]] = simulation.container.read %[[RQ]], %{{.*}} :
// CHECK: %[[UPDATED:.*]] = simulation.aggregate.insert %{{.*}} into %[[REC]][1]
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.container.write %{{.*}}, %{{.*}}, %[[PUB_VAL]] <{owned}> :
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.container.write %{{.*}}, %{{.*}}, %[[UPDATED]] <{owned}> :

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!rec = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !queue}, {name = "x", ordinal = 1 : i32, packed_offset = 0 : i64, type = !int}]>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.rec_t <{hierarchical_name = "top.rec_t", name = "rec_t", node_id = 5 : i64, semantic_type = !rec}> {
        }
        talos.sv.symbol.variable @s8.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 8 : i64, semantic_type = !talos.queue<!queue, 0>}> {
        }
        talos.sv.symbol.variable @s9.rq <{hierarchical_name = "top.rq", lifetime = 1 : i32, name = "rq", node_id = 9 : i64, semantic_type = !talos.queue<!rec, 0>}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 11 : i64}> {
            talos.sv.statement.list <{node_id = 12 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 16 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.q, semantic_type = !talos.queue<!queue, 0>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 23 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6::@s7.x, semantic_type = !int}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "x", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !rec}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.rq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.rq, semantic_type = !talos.queue<!rec, 0>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "99", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s6 <{hierarchical_name = "top", node_id = 6 : i64, semantic_type = !rec}> {
          talos.sv.symbol.field @s6a.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 28 : i64, semantic_type = !queue}> {
          }
          talos.sv.symbol.field @s7.x <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.x", name = "x", node_id = 7 : i64, semantic_type = !int}> {
          }
        }
      }
    }
  }
}
