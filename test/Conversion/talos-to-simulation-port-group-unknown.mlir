// RUN: talos-opt %s --split-input-file --talos-sim-prepare=optimize-input-nets=true | FileCheck %s --implicit-check-not='net = false'

// Every port stays a net where the nets of a use are not known: $dumpvars
// covers the hierarchy, and a string with %v can become a format later (IEEE
// 1800-2023 21.2.1.4, 21.7.1.2). Without the ports that a call of $sdf_annotate
// delays, each port is a net of its own (32.4.4).

// CHECK: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "dump.u.p"
// CHECK: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "string.u.p"
// CHECK-DAG: simulation.net.decl {{.*}}hierarchy "sdf.u_free.p"
// CHECK-DAG: simulation.net.decl {{.*}}hierarchy "sdf.u_free.l.p"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "sdf.u_free.p"

!l = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "dump", name = "dump", node_id = 3 : i64}> {
        talos.sv.symbol.net @a <{hierarchical_name = "dump.a", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !l}> {}
        talos.sv.symbol.instance @u <{node_id = 5 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "dump.u.p", formal_symbol = @r::@t::@b::@u::@lb::@p, formal_type = !l, internal_path = "dump.u.p", internal_symbol = @r::@t::@b::@u::@lb::@n, is_ansi = true, is_net = true, node_id = 6 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "dump.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !l}> {}
          }
          talos.sv.symbol.instance_body @lb <{hierarchical_name = "dump.u", node_id = 8 : i64}> {
            talos.sv.symbol.port @p <{direction = 0 : i32, node_id = 9 : i64, semantic_type = !l}> {}
            talos.sv.symbol.net @n <{hierarchical_name = "dump.u.p", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.procedural_block @pb <{hierarchical_name = "dump", node_id = 11 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$dumpvars", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_symbol = @r::@t::@b}> {}
          }
        }
      }
    }
  }
}

// -----

!l = !talos.integral<1, false, true, 0 : 0, logic>
!s = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "string", name = "string", node_id = 3 : i64}> {
        talos.sv.symbol.net @a <{hierarchical_name = "string.a", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !l}> {}
        talos.sv.symbol.instance @u <{node_id = 5 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "string.u.p", formal_symbol = @r::@t::@b::@u::@lb::@p, formal_type = !l, internal_path = "string.u.p", internal_symbol = @r::@t::@b::@u::@lb::@n, is_ansi = true, is_net = true, node_id = 6 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "string.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !l}> {}
          }
          talos.sv.symbol.instance_body @lb <{hierarchical_name = "string.u", node_id = 8 : i64}> {
            talos.sv.symbol.port @p <{direction = 0 : i32, node_id = 9 : i64, semantic_type = !l}> {}
            talos.sv.symbol.net @n <{hierarchical_name = "string.u.p", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.variable @fmt <{hierarchical_name = "string.format", lifetime = 1 : i32, node_id = 11 : i64, semantic_type = !talos.string}> {
          talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.string}> {
            talos.sv.expression.string_literal <{constant_value = "%v", node_id = 13 : i64, semantic_type = !s}> {}
          }
        }
      }
    }
  }
}

// -----

!w = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!s = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> attributes {sdf_table = "2 1 100 100 3 3:sdf3:sdf1000000 1000000 10:sdf.u_free3:mid1000000 1000000 12:sdf.u_free.l4:leaf1000000 1000000 0 0 2 1 1:p0 1 1 0 0 0 0 0 0 0 2 1:p0 1 1 0 0 0 0 0 0 0 0 0 0 0 0 0 "} {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "sdf", name = "sdf", node_id = 3 : i64}> {
        talos.sv.symbol.net @f <{hierarchical_name = "sdf.free", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !w}> {}
        talos.sv.symbol.instance @u <{name = "u_free", node_id = 5 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "sdf.u_free.p", formal_symbol = @r::@t::@b::@u::@mb::@p1, formal_type = !w, internal_path = "sdf.u_free.p", internal_symbol = @r::@t::@b::@u::@mb::@n1, is_ansi = true, is_net = true, node_id = 6 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 0 : i32} {} {
            talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "sdf.free", referenced_symbol = @r::@t::@b::@f, semantic_type = !w}> {}
          }
          talos.sv.symbol.instance_body @mb <{hierarchical_name = "sdf.u_free", node_id = 8 : i64}> {
            talos.sv.symbol.port @p1 <{direction = 0 : i32, node_id = 9 : i64, semantic_type = !w}> {}
            talos.sv.symbol.net @n1 <{hierarchical_name = "sdf.u_free.p", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !w}> attributes {inferred_input_net} {}
            talos.sv.symbol.instance @l <{name = "l", node_id = 11 : i64}> {
              talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "sdf.u_free.l.p", formal_symbol = @r::@t::@b::@u::@mb::@l::@lb::@p2, formal_type = !w, internal_path = "sdf.u_free.l.p", internal_symbol = @r::@t::@b::@u::@mb::@l::@lb::@n2, is_ansi = true, is_net = true, node_id = 12 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_row = 1 : i32} {} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "sdf.u_free.p", referenced_symbol = @r::@t::@b::@u::@mb::@n1, semantic_type = !w}> {}
              }
              talos.sv.symbol.instance_body @lb <{hierarchical_name = "sdf.u_free.l", node_id = 14 : i64}> {
                talos.sv.symbol.port @p2 <{direction = 0 : i32, node_id = 15 : i64, semantic_type = !w}> {}
                talos.sv.symbol.net @n2 <{hierarchical_name = "sdf.u_free.l.p", is_implicit = false, net_kind = 1 : i32, node_id = 16 : i64, semantic_type = !w}> attributes {inferred_input_net} {}
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @pb <{hierarchical_name = "sdf", node_id = 17 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_symbol = @r::@t::@b}> {
              talos.sv.expression.string_literal <{constant_value = "free.sdf", node_id = 20 : i64, semantic_type = !s}> {}
            }
          }
        }
      }
    }
  }
}
