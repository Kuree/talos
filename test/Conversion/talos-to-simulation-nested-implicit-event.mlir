// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 9.4.2.2: the implicit event list of `@*` covers every net and
// variable read by the statement it controls, including the reads of nested
// statements that follow a nested event control. The outer `@*` here must
// therefore wait on both `b` and `c`, while the nested `@*` waits on `c` alone.

module {
  talos.sv.symbol.definition @s0.nested_implicit_event <{definition_kind = 0 : i32, hierarchical_name = "nested_implicit_event", name = "nested_implicit_event", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.nested_implicit_event <{hierarchical_name = "nested_implicit_event", is_uninstantiated = false, name = "nested_implicit_event", node_id = 3 : i64, referenced_path = "nested_implicit_event", referenced_symbol = @s0.nested_implicit_event}> {
      talos.sv.symbol.instance_body @s4.nested_implicit_event <{hierarchical_name = "nested_implicit_event", name = "nested_implicit_event", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "nested_implicit_event.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.b <{hierarchical_name = "nested_implicit_event.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.c <{hierarchical_name = "nested_implicit_event.c", lifetime = 1 : i32, name = "c", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "nested_implicit_event", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 10 : i64}> {
            }
            talos.sv.statement.block <{node_id = 11 : i64}> {
              talos.sv.statement.list <{node_id = 12 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "nested_implicit_event.a", referenced_symbol = @s1.$root::@s3.nested_implicit_event::@s4.nested_implicit_event::@s5.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "nested_implicit_event.b", referenced_symbol = @s1.$root::@s3.nested_implicit_event::@s4.nested_implicit_event::@s6.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.timed <{node_id = 17 : i64}> {
                  talos.sv.timing.implicit_event <{node_id = 18 : i64}> {
                  }
                  talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "nested_implicit_event.a", referenced_symbol = @s1.$root::@s3.nested_implicit_event::@s4.nested_implicit_event::@s5.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "nested_implicit_event.c", referenced_symbol = @s1.$root::@s3.nested_implicit_event::@s4.nested_implicit_event::@s7.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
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
  }
}

// CHECK: simulation.func private @unit_0(
// CHECK: simulation.suspend.any %[[B:.*]], %[[C:.*]] edges
// CHECK: simulation.ref.load %[[B]]
// CHECK: simulation.suspend.change %[[C]]
