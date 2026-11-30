// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

!logic = !talos.integral<1, false, true, 0 : 0, logic>

module {
  talos.sv.symbol.definition @s0.path_extra_input <{
      definition_kind = 0 : i32, hierarchical_name = "path_extra_input",
      name = "path_extra_input", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @s1.$root <{
      hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
        hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.path_extra_input <{
        hierarchical_name = "path_extra_input", is_uninstantiated = false,
        name = "path_extra_input", node_id = 3 : i64,
        referenced_path = "path_extra_input",
        referenced_symbol = @s0.path_extra_input
    }> {
      talos.sv.symbol.instance_body @s4.path_extra_input <{
        hierarchical_name = "path_extra_input", name = "path_extra_input",
        node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.net @s5.source <{
            hierarchical_name = "path_extra_input.source", is_implicit = false,
            name = "source",
            net_kind = 1 : i32, node_id = 5 : i64,
            semantic_type = !logic}> {}
        talos.sv.symbol.net @s6.control <{
            hierarchical_name = "path_extra_input.control", is_implicit = false,
            name = "control",
            net_kind = 1 : i32, node_id = 6 : i64,
            semantic_type = !logic}> {}
        talos.sv.symbol.net @s7.output <{
            hierarchical_name = "path_extra_input.output", is_implicit = false,
            name = "output",
            net_kind = 1 : i32, node_id = 7 : i64,
            semantic_type = !logic}> {}
        talos.sv.symbol.continuous_assign @s8 <{
          hierarchical_name = "path_extra_input", node_id = 8 : i64
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.expression.assignment <{
              assignment_kind = 0 : i32, node_id = 9 : i64,
              semantic_type = !logic}> {
            talos.sv.expression.named_value <{
                node_id = 10 : i64,
                referenced_path = "path_extra_input.output",
                referenced_symbol = @s1.$root::@s3.path_extra_input::@s4.path_extra_input::@s7.output,
                semantic_type = !logic}> {}
            talos.sv.expression.binary_op <{
                node_id = 11 : i64, operator_kind = 19 : i32,
                semantic_type = !logic}> {
              talos.sv.expression.named_value <{
                  node_id = 12 : i64,
                  referenced_path = "path_extra_input.source",
                  referenced_symbol = @s1.$root::@s3.path_extra_input::@s4.path_extra_input::@s5.source,
                  semantic_type = !logic}> {}
              talos.sv.expression.named_value <{
                  node_id = 13 : i64,
                  referenced_path = "path_extra_input.control",
                  referenced_symbol = @s1.$root::@s3.path_extra_input::@s4.path_extra_input::@s6.control,
                  semantic_type = !logic}> {}
            }
          }
        }
        talos.sv.symbol.specify_block @s9 <{
            hierarchical_name = "path_extra_input", node_id = 14 : i64
        }> {
          talos.sv.symbol.timing_path @s10 <{
            hierarchical_name = "path_extra_input", node_id = 15 : i64
          }> attributes {
            talos.simple_timing_path,
            timing_connection_full = false,
            timing_delay_fs = array<i64: 2000000>,
            timing_input_terminals = [{low = 0 : i64,
                path = "path_extra_input.source", root_width = 1 : i64,
                width = 1 : i64}],
            timing_output_terminal = {low = 0 : i64,
                path = "path_extra_input.output", root_width = 1 : i64,
                width = 1 : i64},
            timing_polarity = 0 : i32
          } {}
        }
      }
    }
  }
}

// A control-only activation has no applicable module path and therefore uses
// the masked runtime's immediate outside-path update. Source activations retain
// the declared two-tick path delay.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[ACTIVE:.+]] = simulation.logic.case_difference_mask
// CHECK: %[[RISE:.+]] = simulation.time.constant 2
// CHECK: %[[FALL:.+]] = simulation.time.constant 2
// CHECK: %[[OFF:.+]] = simulation.time.constant 2
// CHECK: simulation.driver.drive_inertial_path
// CHECK-SAME: active %[[ACTIVE]]
// CHECK-SAME: after[%[[RISE]], %[[FALL]], %[[OFF]]]
// CHECK: simulation.suspend.any
// CHECK-NOT: talos.sv.
