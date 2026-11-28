// RUN: talos-opt %s --talos-sim-thread-runtime-statuses | FileCheck %s

// IEEE 1800-2023 9.7, 35.5.3: a DPI call that reenters the design may run an
// exported subroutine that kills the calling process. The call reports
// TALOS_RT_PROCESS_KILLED_CURRENT, so its status check, like that of a call
// whose callee may kill its caller, ends the process without a failure. A
// function that makes such a call returns the status to its own caller.

// CHECK-LABEL: simulation.func @caller(
// CHECK: %[[DIRECT:.*]] = simulation.dpi.call "call_die"
// CHECK-NEXT: simulation.status.check %[[DIRECT]] caller_kill
// CHECK: simulation.call @wrapped(
// CHECK: simulation.status.check %{{.*}} caller_kill
// CHECK-LABEL: simulation.func private @wrapped(
// CHECK: %[[NESTED:.*]] = simulation.dpi.call "call_die"
// CHECK: %[[BITS:.*]] = runtime.status.to_bits %[[NESTED]]
// CHECK-NEXT: simulation.return %[[BITS]] : i32
module {
  simulation.design @dpi_export_kill {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.caller"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.die"
    simulation.code_unit.decl 4 in 0 function hierarchy "top.wrapped"
    simulation.storage.decl 0 in 0 : !simulation.process design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %process = simulation.spawn @caller(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func @caller(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      %slot = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.process>
      %current = simulation.process.current
      simulation.ref.store %current to %slot : !simulation.process, !simulation.ref<!simulation.process>
      %status = simulation.dpi.call "call_die" id 7 scope 0 context %ctx : !simulation.context() {abi_signature = [], aggregate_layouts = [], is_context = true, is_pure = false, is_task = false, open_array_layouts = [], source_column = 1 : i32, source_file = "top.sv", source_line = 1 : i32} : () -> !runtime.status
      simulation.status.check %status
      simulation.call @wrapped(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    simulation.func private @wrapped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 4 : i64} {
      %status = simulation.dpi.call "call_die" id 7 scope 0 context %ctx : !simulation.context() {abi_signature = [], aggregate_layouts = [], is_context = true, is_pure = false, is_task = false, open_array_layouts = [], source_column = 1 : i32, source_file = "top.sv", source_line = 1 : i32} : () -> !runtime.status
      simulation.status.check %status
      simulation.return
    }

    simulation.func @die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 3 : i64, dpi.export_body} {
      %slot = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.process>
      %target = simulation.ref.load %slot : !simulation.ref<!simulation.process> -> !simulation.process
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }
  }
}
