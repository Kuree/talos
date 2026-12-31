// RUN: talos-opt %s --split-input-file --talos-sim-prepare=optimize-input-nets=true | FileCheck %s --implicit-check-not='net.decl {{.*}}hierarchy "known.u.p"'
// RUN: talos-opt %s --split-input-file --talos-sim-prepare=optimize-input-nets=false | FileCheck %s --implicit-check-not='net.decl {{.*}}hierarchy "known.u.p"'

// Both calls run during simulation (32.4.4). Row 0 has no known loads.
// Only in the second table did the importer read the file.
// CHECK: simulation.net.decl {{.*}}hierarchy "unknown.u.p"
// CHECK: simulation.port.decl {{.*}}hierarchy "known.u.p"

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, hierarchical_name = "unknown", name = "unknown", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> attributes {sdf_table = "2 1 100 100 1 7:unknown1:m1 1 0 0 0 0 1 0 0 0 0:0 0 0 0 0 0 "} {
    talos.sv.symbol.instance @top <{hierarchical_name = "unknown", is_uninstantiated = false, name = "unknown", node_id = 3 : i64, referenced_path = "unknown", referenced_symbol = @topDef}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "unknown", name = "unknown", node_id = 4 : i64}> {
        talos.sv.symbol.net @a <{hierarchical_name = "unknown.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.instance @u <{hierarchical_name = "unknown.u", is_uninstantiated = false, name = "u", node_id = 6 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "unknown.u.p", formal_symbol = @pp, formal_type = !logic, internal_path = "unknown.u.p", internal_symbol = @p, is_ansi = true, is_net = true, node_id = 7 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "unknown.a", referenced_symbol = @a, semantic_type = !logic}> {}
          }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "unknown.u", name = "leaf", node_id = 9 : i64}> {
            talos.sv.symbol.port @pp <{direction = 0 : i32, hierarchical_name = "unknown.u.p", name = "p", node_id = 10 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "unknown.u.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !logic}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "unknown", node_id = 12 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, sdf_runtime = {call = 0 : i32, log = ""}, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.m", system_scope_path = "unknown", system_scope_symbol = @body}> {
              talos.sv.expression.string_literal <{constant_value = "a.sdf", node_id = 15 : i64, semantic_type = !talos.string}> {}
            }
          }
        }
      }
    }
  }
}

// -----

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @leaf <{definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @topDef <{definition_kind = 0 : i32, hierarchical_name = "known", name = "known", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> attributes {sdf_table = "2 1 100 100 1 5:known1:m1 1 0 0 0 0 1 0 0 0 0:1 0 0 0 0 0 "} {
    talos.sv.symbol.instance @top <{hierarchical_name = "known", is_uninstantiated = false, name = "known", node_id = 3 : i64, referenced_path = "known", referenced_symbol = @topDef}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "known", name = "known", node_id = 4 : i64}> {
        talos.sv.symbol.net @a <{hierarchical_name = "known.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.instance @u <{hierarchical_name = "known.u", is_uninstantiated = false, name = "u", node_id = 6 : i64, referenced_path = "leaf", referenced_symbol = @leaf}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "known.u.p", formal_symbol = @pp, formal_type = !logic, internal_path = "known.u.p", internal_symbol = @p, is_ansi = true, is_net = true, node_id = 7 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "known.a", referenced_symbol = @a, semantic_type = !logic}> {}
          }
          talos.sv.symbol.instance_body @ub <{hierarchical_name = "known.u", name = "leaf", node_id = 9 : i64}> {
            talos.sv.symbol.port @pp <{direction = 0 : i32, hierarchical_name = "known.u.p", name = "p", node_id = 10 : i64, semantic_type = !logic}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "known.u.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !logic}> attributes {inferred_input_net} {}
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "known", node_id = 12 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sdf_annotate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, sdf_runtime = {call = 0 : i32, log = ""}, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.m", system_scope_path = "known", system_scope_symbol = @body}> {
              talos.sv.expression.string_literal <{constant_value = "a.sdf", node_id = 15 : i64, semantic_type = !talos.string}> {}
            }
          }
        }
      }
    }
  }
}
