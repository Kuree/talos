// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s

module {
  talos.sv.symbol.definition @m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @m}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> {
        talos.sv.type.covergroup_type @cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 2 : i32, has_coverage_event = false, hierarchical_name = "m.cg", name = "cg", node_id = 8 : i64, sample_formal_count = 1 : i64, sample_formals = [@samples], semantic_type = !talos.covergroup_handle<@root::@body::@cg>}> {
          talos.sv.symbol.formal_argument @samples <{direction = 1 : i32, hierarchical_name = "m.cg::samples", is_coverage_sample_formal, name = "samples", node_id = 9 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>}> {
          }
        }
      }
    }
  }
}

// CHECK: coverage formals must be input or ref values with signless integer, four-state logic, real, string, container, fixed aggregate, class handle, chandle, event, covergroup, process, virtual interface, semaphore, or mailbox type
