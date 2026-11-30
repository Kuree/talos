// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.13: an array operand of an `inside` set contributes
// every one of its elements to the membership disjunction.  A queue's element
// count is only known at run time, so the disjunction is accumulated by a loop
// over the container rather than by unrolling it.

module {
  talos.sv.symbol.definition @s0.t <{
    definition_kind = 0 : i32, hierarchical_name = "t", name = "t",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.t <{
      hierarchical_name = "t", is_uninstantiated = false, name = "t",
      node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t
    }> {
      talos.sv.symbol.instance_body @s4.t <{
        hierarchical_name = "t", name = "t", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.q <{
          hierarchical_name = "t.q", lifetime = 1 : i32, name = "q",
          node_id = 5 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
        }
        talos.sv.symbol.variable @s6.sel <{
          hierarchical_name = "t.sel", lifetime = 1 : i32, name = "sel",
          node_id = 6 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
        }
        talos.sv.symbol.variable @s7.r <{
          hierarchical_name = "t.r", lifetime = 1 : i32, name = "r",
          node_id = 7 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
        }> {
        }
        talos.sv.symbol.procedural_block @s8 <{
          hierarchical_name = "t", node_id = 8 : i64, procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 9 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32, node_id = 10 : i64,
              semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 11 : i64, referenced_path = "t.r",
                referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.r,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {
              }
              talos.sv.expression.conversion <{
                node_id = 12 : i64,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
              }> attributes {
                is_signed = false
              } {
                talos.sv.expression.inside <{
                  item_count = 1 : i64, node_id = 13 : i64,
                  semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 14 : i64,
                    referenced_path = "t.sel",
                    referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.sel,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {
                  }
                  talos.sv.expression.named_value <{
                    node_id = 15 : i64,
                    referenced_path = "t.q",
                    referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.q,
                    semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                  }> attributes {
                    is_signed = false
                  } {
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
// CHECK-DAG: %[[ZERO:.*]] = arith.constant 0 : i64
// CHECK-DAG: %[[FALSE:.*]] = arith.constant false
// CHECK: %[[SEL:.*]] = simulation.ref.load %arg2 : !simulation.ref<i32> -> i32
// CHECK: %[[QUEUE:.*]] = simulation.ref.load %arg1
// CHECK: %[[SIZE:.*]] = simulation.container.size %[[QUEUE]]
// CHECK: cf.br ^bb1(%[[ZERO]], %[[FALSE]] : i64, i1)
// CHECK: ^bb1(%[[INDEX:.*]]: i64, %[[ACC:.*]]: i1):
// CHECK: %[[MORE:.*]] = arith.cmpi ult, %[[INDEX]], %[[SIZE]] : i64
// CHECK: cf.cond_br %[[MORE]], ^bb2, ^bb3(%[[ACC]] : i1)
// CHECK: ^bb2:
// CHECK: %[[ELEM:.*]] = simulation.container.read %[[QUEUE]], %[[INDEX]]
// CHECK: %[[EQ:.*]] = arith.cmpi eq, %[[SEL]], %[[ELEM]] : i32
// CHECK: %[[NEXTACC:.*]] = arith.ori %[[ACC]], %[[EQ]] : i1
// CHECK: ^bb3(%[[RESULT:.*]]: i1):
// CHECK: simulation.ref.store %[[RESULT]] to %arg3
