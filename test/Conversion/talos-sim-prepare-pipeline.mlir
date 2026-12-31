// RUN: talos-opt %s --talos-sim-prepare --dump-pass-pipeline -o /dev/null 2>&1 | FileCheck %s --check-prefix=DEFAULT
// RUN: talos-opt %s '--talos-sim-prepare=optimize-input-nets=true optimize-partial-outputs=false prune-unused-coverage=false preserve-vpi-method-bindings=false preserve-vpi-box-bindings=false enable-vpi-timing-writes=true preserve-vpi-frames=true' --dump-pass-pipeline -o /dev/null 2>&1 | FileCheck %s --check-prefix=SET

// talos-sim-prepare is talos-sim-prepare-inventory, then
// talos-sim-prepare-design. Its defaults are theirs, and each of its options
// reaches the pass that has it.

// DEFAULT: builtin.module(
// DEFAULT-NEXT: talos-sim-prepare-inventory{preserve-vpi-method-bindings=true prune-unused-coverage=true},
// DEFAULT-NEXT: talos-sim-prepare-design{enable-vpi-timing-writes=false optimize-input-nets=false optimize-partial-outputs=true preserve-vpi-box-bindings=true preserve-vpi-frames=false preserve-vpi-method-bindings=true}
// DEFAULT-NEXT: )

// SET: builtin.module(
// SET-NEXT: talos-sim-prepare-inventory{preserve-vpi-method-bindings=false prune-unused-coverage=false},
// SET-NEXT: talos-sim-prepare-design{enable-vpi-timing-writes=true optimize-input-nets=true optimize-partial-outputs=false preserve-vpi-box-bindings=false preserve-vpi-frames=true preserve-vpi-method-bindings=false}
// SET-NEXT: )
module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
      }
    }
  }
}
