// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t
// RUN: FileCheck %s < %t

!word = !simulation.logic<8>
!ref = !simulation.ref<!word>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @waits {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !word design
    simulation.storage.decl 1 in 0 : !word design
    simulation.code_unit.decl 1 in 0 initial hierarchy "waits.reader"

    // The captured word expands to two physical arguments before the handles.
    // CHECK-LABEL: simulation.func @reader(
    // CHECK: schedule.suspend.any
    // CHECK: schedule.state.load @__talos_state_value[0]
    // CHECK: schedule.state.load @__talos_state_unknown[0]
    simulation.func @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
                            %word: !word {simulation.capture_kind = 2 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      simulation.suspend.any %a, %b, %word, %a, %b edges [0, 1] to ^body : !ref, !ref, !word, !ref, !ref
    ^body(%captured: !word, %first: !ref, %second: !ref):
      %v = simulation.ref.load %first : !ref -> !word
      simulation.ref.store %captured to %second : !word, !ref
      simulation.ref.store %v to %second : !word, !ref
      simulation.return
    }
  }
}
