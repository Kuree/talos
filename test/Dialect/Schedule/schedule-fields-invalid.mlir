// RUN: talos-opt %s --split-input-file --verify-diagnostics

// Typed scheduling fields have their payload and belong on one kind of
// operation: a function's roles, a fixed NBA slot global's field, a module's
// VPI write profile.
module attributes {schedule.eval.writable_vpi} {
  llvm.mlir.global internal @slot() {schedule.nba.slot = #schedule.nba_slot<site = 3, field = unknown>} : i64
  llvm.func @kernel() attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel|eval_body>} {
    llvm.return
  }
  func.func @body() attributes {schedule.eval.role = #schedule.eval_role<eval_body>} {
    return
  }
}

// -----
// expected-error @+1 {{attribute 'schedule.eval.role' has the wrong payload kind}}
llvm.func @kernel() attributes {schedule.eval.role = 3 : i32} {
  llvm.return
}

// -----
// expected-error @+1 {{attribute 'schedule.eval.role' belongs on a function}}
llvm.mlir.global internal @kernel() {schedule.eval.role = #schedule.eval_role<eval_body>} : i64

// -----
// expected-error @+1 {{attribute 'schedule.nba.slot' has the wrong payload kind}}
llvm.mlir.global internal @slot() {schedule.nba.slot = 3 : i64} : i64

// -----
// expected-error @+1 {{attribute 'schedule.nba.slot' belongs on an llvm.mlir.global}}
llvm.func @slot() attributes {schedule.nba.slot = #schedule.nba_slot<site = 3, field = value>} {
  llvm.return
}

// -----
// expected-error @+1 {{attribute 'schedule.eval.writable_vpi' has the wrong payload kind}}
module attributes {schedule.eval.writable_vpi = true} {
}

// -----
// expected-error @+1 {{attribute 'schedule.eval.writable_vpi' belongs on a module}}
llvm.func @guard() attributes {schedule.eval.writable_vpi} {
  llvm.return
}

// -----
simulation.design @resume {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.code_unit.decl 1 in 0 always hierarchy "wait"
  simulation.func private @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 1 : i64}> {
    cf.br ^wait
  ^wait:
    // expected-error @+1 {{attribute 'schedule.fused_observed_resume' has the wrong payload kind}}
    simulation.suspend.edge posedge %clk to ^wait <{resume_region = 8 : i32}> {schedule.fused_observed_resume = true} : !simulation.ref<i1>
  }
}

// -----
simulation.design @resume {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 initial hierarchy "wait"
  simulation.func private @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
    cf.br ^wait
  ^wait:
    %delay = simulation.time.constant 5
    // expected-error @+1 {{attribute 'schedule.fused_observed_resume' belongs on an edge suspension}}
    simulation.suspend.delay %delay to ^wait {schedule.fused_observed_resume}
  }
}

// -----
simulation.design @resume {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.code_unit.decl 1 in 0 always hierarchy "wait"
  simulation.func private @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 1 : i64}> {
    cf.br ^rise
  ^rise:
    // expected-error @+1 {{attribute 'schedule.fused_observed_resume' belongs on the only suspension of a process}}
    simulation.suspend.edge posedge %clk to ^fall <{resume_region = 8 : i32}> {schedule.fused_observed_resume} : !simulation.ref<i1>
  ^fall:
    simulation.suspend.edge negedge %clk to ^rise <{resume_region = 8 : i32}> : !simulation.ref<i1>
  }
}

// -----
simulation.design @resume {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 task hierarchy "wait"
  simulation.func private @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
    // expected-error @+1 {{attribute 'schedule.fused_observed_resume' belongs on the only suspension of a process}}
    simulation.suspend.edge posedge %clk to ^done {schedule.fused_observed_resume} : !simulation.ref<i1>
  ^done:
    simulation.return
  }
}
