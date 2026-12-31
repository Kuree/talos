// RUN: talos-opt %s --talos-sim-build-compute-graph --verify-diagnostics -o /dev/null
// RUN: talos-opt %s --encode-talos-sim-to-bytecode --verify-diagnostics -o /dev/null

// The passes that simulation IR can start with refuse a $strobe that changes a
// variable (IEEE 1800-2023 4.4.2.9). The attribute of a store that makes the
// element for a reference does not hide one that has another shape.

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @postponed_store {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design hierarchy "top.value"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.strobe"
    simulation.func @strobe(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i8
      %value = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      // expected-error @below {{this changes 'top.value', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %value : i8, !simulation.ref<i8>
      // expected-error @below {{this changes 'top.value', which is not allowed in the Postponed region}}
      simulation.ref.store %one to %value {simulation.makes_referenced_element} : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}
