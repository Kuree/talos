// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=false | FileCheck %s

// The port of `leaf` is connected to a net, so the two nets could be one, and
// the connection would have no process (IEEE 1800-2023 23.3.3.7). Here an
// assignment copies the value, since x and z need a conversion, and since both
// ports are variables with optimization. It takes no seed, so that the
// processes of the design draw the same values in all modes (18.14.1):
//
//   module leaf(input bit q); endmodule
//   module mid(input logic p); leaf l(p); int r; initial r = $urandom; endmodule
//   module top; bit a; mid m(a); endmodule

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: simulation.random.initialization_enter
// CHECK-NEXT: simulation.spawn @[[FROM_VARIABLE:unit_[0-9]+]](
// CHECK-NEXT: simulation.random.initialization_leave
// CHECK-NOT: simulation.random
// CHECK: simulation.spawn @[[FROM_PORT:unit_[0-9]+]](
// CHECK: simulation.random.initialization_enter
// CHECK-NEXT: simulation.spawn @[[INITIAL:unit_[0-9]+]](
// CHECK: simulation.func private @[[FROM_PORT]]({{.*}}entry_kind = 9 {{.*}}schedule.detached_random

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, name = "leaf", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @mid <{definition_kind = 0 : i32, name = "mid", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.instance @m <{hierarchical_name = "top.m", name = "m", node_id = 7 : i64, referenced_path = "mid", referenced_symbol = @mid}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.m.p", formal_symbol = @root::@top_i::@top_b::@m::@mid_b::@p, formal_type = !logic, internal_path = "top.m.p", internal_symbol = @root::@top_i::@top_b::@m::@mid_b::@p_net, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.conversion <{node_id = 28 : i64, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.a", referenced_symbol = @root::@top_i::@top_b::@a, semantic_type = !bit}> {}
            }
          }
          talos.sv.symbol.instance_body @mid_b <{hierarchical_name = "top.m", name = "mid", node_id = 10 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
            talos.sv.symbol.port @p <{direction = 0 : i32, hierarchical_name = "top.m.p", name = "p", node_id = 11 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @p_net <{hierarchical_name = "top.m.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !logic}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @l <{hierarchical_name = "top.m.l", name = "l", node_id = 13 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "q", formal_ordinal = 0 : i64, formal_path = "top.m.l.q", formal_symbol = @root::@top_i::@top_b::@m::@mid_b::@l::@leaf_b::@q, formal_type = !bit, internal_path = "top.m.l.q", internal_symbol = @root::@top_i::@top_b::@m::@mid_b::@l::@leaf_b::@q_net, is_ansi = true, is_net = true, node_id = 14 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
              } {
                talos.sv.expression.conversion <{node_id = 29 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.m.p", referenced_symbol = @root::@top_i::@top_b::@m::@mid_b::@p_net, semantic_type = !logic}> {}
                }
              }
              talos.sv.symbol.instance_body @leaf_b <{hierarchical_name = "top.m.l", name = "leaf", node_id = 16 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
                talos.sv.symbol.port @q <{direction = 0 : i32, hierarchical_name = "top.m.l.q", name = "q", node_id = 17 : i64, semantic_type = !bit}> {}
                talos.sv.symbol.net @q_net <{hierarchical_name = "top.m.l.q", is_implicit = false, name = "q", net_kind = 1 : i32, node_id = 18 : i64, semantic_type = !bit}> attributes {inferred_input_net} {}
              }
            }
            talos.sv.symbol.variable @r <{hierarchical_name = "top.m.r", lifetime = 1 : i32, name = "r", node_id = 19 : i64, semantic_type = !int}> {}
            talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top.m", node_id = 20 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
              talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.m.r", referenced_symbol = @root::@top_i::@top_b::@m::@mid_b::@r, semantic_type = !int}> {}
                  talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !int}> {
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$urandom", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>, subroutine_kind = 0 : i32}> {}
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
