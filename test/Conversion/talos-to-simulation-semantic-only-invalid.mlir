// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2017 Clauses 30 and 31 define executable specify and timing-check
// behavior. Until their roadmap chunks land, preparation must reject the
// retained semantic nodes instead of silently erasing them. The empty static
// checker instance (Clause 17) is executable.

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.symbol.checker @checker <{hierarchical_name = "check", name = "check", node_id = 3 : i64, port_count = 0 : i64, port_paths = [], port_symbols = []}> {
      }
    }
    talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
      talos.sv.symbol.checker_instance @checker_instance <{connection_actual_kinds = array<i64>, connection_attribute_counts = array<i64>, connection_count = 0 : i64, connection_formal_paths = [], connection_formal_symbols = [], connection_has_actual = array<i64>, connection_has_output_initial = array<i64>, hierarchical_name = "top.c", is_procedural = false, name = "c", node_id = 5 : i64, referenced_checker_path = "check", referenced_checker_symbol = @root::@unit::@checker}> {
      }
      talos.sv.symbol.specify_block @specify <{hierarchical_name = "top", node_id = 6 : i64}> {
        talos.sv.symbol.timing_path @path <{hierarchical_name = "top", node_id = 7 : i64}> {
        }
        talos.sv.symbol.pulse_style @pulse <{hierarchical_name = "top", node_id = 8 : i64}> {
        }
        talos.sv.symbol.system_timing_check @timing_check <{hierarchical_name = "top", node_id = 9 : i64}> {
        }
      }
    }
  }
}

// CHECK-NOT: checker
// CHECK: error: IEEE 1800-2017 Clause 30 specify timing paths are not executable yet for this form
// CHECK: error: IEEE 1800-2017 Clause 31 system timing checks are retained in semantic IR but are not executable yet
