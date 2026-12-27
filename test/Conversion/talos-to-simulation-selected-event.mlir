// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 15.5.5.1. @(a[i].e) waits on the event selected at entry.
// CHECK: %[[FIELD:.*]] = simulation.class.field_ref
// CHECK: %[[EVENT:.*]] = simulation.managed.load %[[FIELD]]
// CHECK-NOT: simulation.observer.bind
// CHECK: simulation.suspend.event %[[EVENT]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!box = !talos.class_handle<@root::@body::@Box>
!map = !talos.assoc<!int, !box, false>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @dut <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @Box <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Box", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Box", node_id = 4 : i64, semantic_type = !box}> {
          talos.sv.symbol.class_property @e <{hierarchical_name = "top.Box::e", name = "e", node_id = 5 : i64, semantic_type = !talos.event}> {}
        }
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !map}> {}
        talos.sv.symbol.variable @i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @watch <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 10 : i64}> {
              talos.sv.expression.member_access <{node_id = 11 : i64, referenced_path = "top.Box::e", referenced_symbol = @root::@dut::@body::@Box::@e, semantic_type = !talos.event}> attributes {member_name = "e"} {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !box}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.a", referenced_symbol = @root::@dut::@body::@a, semantic_type = !map}> {}
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.i", referenced_symbol = @root::@dut::@body::@i, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 15 : i64}> {}
          }
        }
      }
    }
  }
}
