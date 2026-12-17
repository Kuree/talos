// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 21.3.1, 21.3.2: an $fstrobe or $fmonitor writes to the files
// its descriptor names at the call. The call evaluates the descriptor and
// records the file epoch; the display keeps the channels still open since.

module {
  talos.sv.symbol.definition @s0.top <{
    definition_kind = 0 : i32,
    hierarchical_name = "top",
    name = "top",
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
    talos.sv.symbol.instance @s3.top <{
      hierarchical_name = "top",
      is_uninstantiated = false,
      name = "top",
      node_id = 3 : i64,
      referenced_path = "top",
      referenced_symbol = @s0.top
    }> {
      talos.sv.symbol.instance_body @s4.top <{
        hierarchical_name = "top",
        name = "top",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.procedural_block @s5 <{
          hierarchical_name = "top",
          node_id = 5 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 6 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 2 : i64,
              callee_name = "$fstrobe",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 7 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 1 : i32,
              system_library_cell = "work.top",
              system_scope_path = "top",
              system_scope_symbol = @s1.$root::@s3.top::@s4.top
            }> {
              talos.sv.expression.integer_literal <{
                constant_value = "2",
                node_id = 8 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> {
              }
              talos.sv.expression.integer_literal <{
                constant_value = "0",
                node_id = 9 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> {
              }
            }
          }
          talos.sv.statement.expression_statement <{
            node_id = 10 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 2 : i64,
              callee_name = "$fmonitor",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 11 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 1 : i32,
              system_library_cell = "work.top",
              system_scope_path = "top",
              system_scope_symbol = @s1.$root::@s3.top::@s4.top
            }> {
              talos.sv.expression.integer_literal <{
                constant_value = "2",
                node_id = 12 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> {
              }
              talos.sv.expression.integer_literal <{
                constant_value = "0",
                node_id = 13 : i64,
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

// CHECK: simulation.func private @[[STROBE:unit_0[.][^(]+]](%arg0: !simulation.context {{.*}}, %arg1: i32 {{.*}}, %arg2: i64
// CHECK: %[[OPEN:.*]] = simulation.file.bound_channels %arg0, %{{.*}}, %arg2
// CHECK: simulation.display %arg0 to %[[OPEN]](
// CHECK: simulation.func private @[[MONITOR:unit_0[.][^(]+]](%arg0: !simulation.context {{.*}}, %arg1: i32 {{.*}}, %arg2: i64
// CHECK: simulation.monitor.current
// CHECK: %[[OPEN:.*]] = simulation.file.bound_channels %arg0, %{{.*}}, %arg2
// CHECK: simulation.display %arg0 to %[[OPEN]](
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[FILES:.*]] = arith.constant 2 : i32
// CHECK: %[[EPOCH:.*]] = simulation.file.epoch
// CHECK: simulation.spawn @[[STROBE]](%arg0, %[[FILES]], %[[EPOCH]])
// CHECK: %[[PROCESS:.*]] = simulation.spawn @[[MONITOR]](%arg0, %[[FILES]], %[[EPOCH]])
// CHECK: simulation.monitor.register %[[PROCESS]] file %[[FILES]] epoch %[[EPOCH]]
