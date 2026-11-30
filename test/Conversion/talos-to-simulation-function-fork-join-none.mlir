// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s5.spawn <{default_lifetime = 0 : i32, hierarchical_name = "top.spawn", name = "spawn", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_kind = 3 : i32, node_id = 6 : i64}> {
            talos.sv.statement.block <{node_id = 7 : i64}> {
              talos.sv.statement.list <{node_id = 8 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 9 : i64, referenced_path = "top.spawn.local", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.spawn::@s6::@s7.local}> {
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.timed <{node_id = 11 : i64}> {
                  talos.sv.timing.delay <{node_id = 12 : i64}> {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.statement.empty <{node_id = 14 : i64}> {
                  }
                }
              }
            }
          }
          talos.sv.symbol.statement_block @s6 <{block_kind = 0 : i32, hierarchical_name = "top.spawn", node_id = 15 : i64}> {
            talos.sv.symbol.variable @s7.local <{hierarchical_name = "top.spawn.local", lifetime = 0 : i32, name = "local", node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 17 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "spawn", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 19 : i64, referenced_path = "top.spawn", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.spawn, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}

// The function remains a zero-time function; only its detached branch owns
// the suspension.
// CHECK: simulation.vpi_object.anchor {{.*}} type 20 {{.*}} hierarchy "top.spawn" {{.*}}vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 50 : i32, value = true>{{.*}}]>
// CHECK: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} function hierarchy "top.spawn"
// CHECK: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} fork hierarchy "top.spawn.$fork.6.0"
// CHECK-LABEL: simulation.func private @unit_0.fork.6.0.0(%{{.*}}: !simulation.context {simulation.capture_kind = 0 : i32}) <{
// CHECK-NOT: simulation.static.once
// CHECK: simulation.suspend.delay
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.spawn @unit_0.fork.6.0.0
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.return
// CHECK-NOT: talos.sv.
