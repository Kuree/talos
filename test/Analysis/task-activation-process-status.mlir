// RUN: talos-opt %s --test-talos-task-activation -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 9.7, 21.2.3: reading a process status does not follow time on
// every step; monitors watch process state changes through process_state.

// CHECK-LABEL: @reads_status:{{$}}

!ctx = !simulation.context

module {
  simulation.design @process_status_activation {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "reads_status"

    simulation.func private @reads_status(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %p: !simulation.process {simulation.capture_kind = 1 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.process.status %p
      simulation.return %s : i32
    }
  }
}
