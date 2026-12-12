// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// With writable VPI, a callback between the publications of two connected nets
// could write the one whose own change is not captured yet. A process that can
// reach a callback holds the callbacks until both nets are published. An eval
// body cannot: its owner runs as bytecode while either net is watched or
// written, and a runtime call that the eval closure does not admit rejects the
// compiled schedule of the whole design. Neither resolves the nets in the
// runtime, which costs time on every drive, watched or not.
!driver = !simulation.driver<!simulation.logic<8>>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  runtime.execution_flags = #runtime.execution_flags<vpi_write>
} {
  simulation.design @alias {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "alias.process"
    simulation.code_unit.decl 2 in 0 function hierarchy "alias.eval"
    simulation.net.decl 0 in 0 : !simulation.logic<8> design
    simulation.net.decl 1 in 0 : !simulation.logic<8> design
    simulation.net.connect.decl 0 in 0 0[0] to 1[0] width 8 reversed = false
    simulation.driver.decl 0 in 0 drives 1 : !simulation.logic<8> design

    // CHECK-LABEL: llvm.func @process
    // CHECK-NOT: resolve_drivers
    // CHECK-NOT: static_transition
    // CHECK: %[[HELD:[0-9]+]] = llvm.call @talos_rt_v1_vpi_changes_hold(%[[CTX:[0-9]+]])
    // CHECK-COUNT-2: llvm.call @talos_rt_v1_scheduler_static_transition
    // CHECK-NOT: static_transition
    // CHECK: llvm.call @talos_rt_v1_vpi_changes_release(%[[CTX]], %[[HELD]])
    // CHECK-NOT: static_transition
    // CHECK: llvm.return
    simulation.func @process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %driver: !driver {simulation.capture_kind = 5 : i32,
                          simulation.descriptor_id = 0 : i64})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %value = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      simulation.driver.drive %driver = %value : !driver, !simulation.logic<8>
      simulation.return
    }

    // CHECK-LABEL: llvm.func @eval
    // CHECK-NOT: {{resolve_drivers|vpi_changes}}
    // CHECK-COUNT-2: llvm.call @talos_rt_v1_scheduler_static_transition
    // CHECK-NOT: {{resolve_drivers|vpi_changes}}
    // CHECK: llvm.return
    simulation.func @eval(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %driver: !driver {simulation.capture_kind = 5 : i32,
                          simulation.descriptor_id = 0 : i64})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}>
        attributes {schedule.eval.role = #schedule.eval_role<eval_body>} {
      %value = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      simulation.driver.drive %driver = %value : !driver, !simulation.logic<8>
      simulation.return
    }
  }
}
