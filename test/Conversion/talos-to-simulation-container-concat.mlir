// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.container_concat <{
    definition_kind = 0 : i32,
    hierarchical_name = "container_concat",
    name = "container_concat",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit",
      node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.container_concat <{
      hierarchical_name = "container_concat",
      is_uninstantiated = false,
      name = "container_concat",
      node_id = 3 : i64,
      referenced_path = "container_concat",
      referenced_symbol = @s0.container_concat
    }> {
      talos.sv.symbol.instance_body @s4.container_concat <{
        hierarchical_name = "container_concat",
        name = "container_concat",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.array <{
          hierarchical_name = "container_concat.array",
          lifetime = 1 : i32,
          name = "array",
          node_id = 5 : i64,
          semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>
        }> {
          talos.sv.expression.concatenation <{
            node_id = 6 : i64,
            semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>
          }> {
            talos.sv.expression.integer_literal <{
              constant_value = "1",
              node_id = 7 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> {
            }
            talos.sv.expression.integer_literal <{
              constant_value = "2",
              node_id = 8 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> {
            }
            talos.sv.expression.integer_literal <{
              constant_value = "3",
              node_id = 9 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> {
            }
            talos.sv.expression.integer_literal <{
              constant_value = "4",
              node_id = 10 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> {
            }
          }
        }
        talos.sv.symbol.variable @s11.queue <{
          hierarchical_name = "container_concat.queue",
          lifetime = 1 : i32,
          name = "queue",
          node_id = 11 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
        }
        talos.sv.symbol.procedural_block @s12 <{
          hierarchical_name = "container_concat",
          node_id = 12 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 13 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 14 : i64,
              semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
            }> {
              talos.sv.expression.named_value <{
                node_id = 15 : i64,
                referenced_path = "container_concat.queue",
                referenced_symbol = @s1.$root::@s3.container_concat::@s4.container_concat::@s11.queue,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
              }
              talos.sv.expression.concatenation <{
                node_id = 16 : i64,
                semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 17 : i64,
                  referenced_path = "container_concat.queue",
                  referenced_symbol = @s1.$root::@s3.container_concat::@s4.container_concat::@s11.queue,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                }> {
                }
                talos.sv.expression.integer_literal <{
                  constant_value = "42",
                  node_id = 18 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// Scalar elements determine the dynamic-array allocation size and are written
// in source order.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[ARRAY_SIZE:.*]] = arith.constant 4 : i64
// CHECK: %[[ARRAY:.*]] = simulation.container.create %[[ARRAY_SIZE]]
// CHECK-COUNT-4: simulation.container.write %[[ARRAY]]

// A container operand is copied element-by-element before the following scalar
// is appended to the new queue.
// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[SOURCE:.*]] = simulation.ref.load
// CHECK: %[[SOURCE_SIZE:.*]] = simulation.container.size %[[SOURCE]]
// CHECK: %[[QUEUE:.*]] = simulation.container.create
// CHECK: cf.cond_br
// CHECK: %[[ELEMENT:.*]] = simulation.container.read %[[SOURCE]]
// CHECK: simulation.container.write %[[QUEUE]]
// CHECK: cf.br
// CHECK: simulation.container.write %[[QUEUE]]
// CHECK: %[[CLONE:.*]] = simulation.container.clone %[[QUEUE]]
// CHECK: simulation.ref.store %[[CLONE]]
