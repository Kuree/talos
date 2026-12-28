// RUN: talos-opt --split-input-file %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' -o /dev/null 2>&1 | FileCheck %s

// The updates of nonblocking assignments are committed together, so the
// predicate could read a later one (IEEE 1800-2023 4.6(b), 10.4.2). The runtime
// keeps its own image of the state, and --explain-scheduler names the
// assignment, not the fused kernel, which has the place of another process.
// CHECK: late.sv:7:5: remark: the runtime keeps a second copy of the design state, which costs time in every time step: a disable iff reads a signal that may be written here, not provably by an assignment of combinational logic that takes effect at once
// CHECK: talos eval assertion inputs: roots=2 forwarded=0

!ctx = !simulation.context
!ref = !simulation.ref<!simulation.logic<1>>
!clock = !simulation.ref<i1>
!logic = !simulation.logic<1>
!net = !simulation.net<!logic>
!driver = !simulation.driver<!logic>
!observer = !simulation.observer<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  native.closed_executable, native.debug_timing, native.explain_scheduler,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @assertion_storage {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !logic design
    simulation.storage.decl 2 in 0 : !logic design
    simulation.net.decl 0 in 0 : !logic design
    simulation.driver.decl 0 in 0 drives 0 : !logic design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 fork hierarchy "cancel" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "disabled" <{internal}>
    simulation.code_unit.decl 5 in 0 continuous hierarchy "drive"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "first"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "second"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clock
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %reset = simulation.context.net %ctx[0] : !net
      %driver = simulation.context.driver %ctx[0] : !driver
      %drive = simulation.spawn @drive(%ctx, %clk, %driver) : !ctx, !clock, !driver -> !simulation.process
      %first = simulation.spawn @first(%ctx, %reset, %a) : !ctx, !net, !ref -> !simulation.process
      %second = simulation.spawn @second(%ctx, %reset, %b) : !ctx, !net, !ref -> !simulation.process
      %clock = simulation.spawn @clock(%ctx, %clk) : !ctx, !clock -> !simulation.process
      %cancel = simulation.spawn @cancel(%ctx, %a, %b) : !ctx, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !clock -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !clock
      cf.br ^wait
    }
    simulation.func private @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %driver: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^drive
    ^drive:
      %bits = simulation.ref.load %source : !clock -> i1
      %value = simulation.logic.from_bits %bits : i1 -> !logic
      simulation.driver.drive %driver = %value : !driver, !logic
      simulation.suspend.change %source to ^drive : !clock
    }
    simulation.func private @first(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %target: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      cf.br ^copy
    ^copy:
      %value = simulation.net.read %source : !net -> !logic
      simulation.ref.store %value to %target : !logic, !ref
      simulation.suspend.change %source to ^copy : !net
    }
    simulation.func private @second(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %target: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> attributes {schedule.eval.fusion_group = 0 : i32} {
      cf.br ^copy
    ^copy:
      %value = simulation.net.read %source : !net -> !logic
      simulation.nba.enqueue %value to %target : (!logic, !ref) -> () loc("late.sv":7:5)
      simulation.suspend.change %source to ^copy : !net
    }
    simulation.func private @cancel(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      cf.br ^wait
    ^wait:
      %observer = simulation.observer.bind @disabled values(%a, %b, %a, %b : !ref, !ref, !ref, !ref) captures 2 : !observer
      %true = arith.constant true
      simulation.suspend.observe %observer, %true conditions 0 edges [1] indices [-1] to ^resume
          <{resume_region = 2 : i32}> {schedule.concurrent_cancel_level_true} : !observer, i1
    ^resume:
      cf.br ^wait
    }
    simulation.func private @disabled(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel_observer, schedule.detached_controls,
                    schedule.observer_four_state = false, schedule.observer_width = 1 : i32,
                    simulation.observer_result = 2 : i32} {
      %x = simulation.ref.load %a : !ref -> !logic
      %y = simulation.ref.load %b : !ref -> !logic
      %differ = simulation.logic.compare case_ne %x, %y : (!logic, !logic) -> i1
      simulation.return %differ : i1
    }
  }
}

// -----

// The same for a store that takes the place of a nonblocking assignment.
// CHECK: late.sv:8:5: remark: the runtime keeps a second copy of the design state, which costs time in every time step: continuous assignment: a disable iff reads a signal that may be written here, not provably by an assignment of combinational logic that takes effect at once
// CHECK: talos eval assertion inputs: roots=2 forwarded=0

!ctx = !simulation.context
!ref = !simulation.ref<!simulation.logic<1>>
!clock = !simulation.ref<i1>
!logic = !simulation.logic<1>
!net = !simulation.net<!logic>
!driver = !simulation.driver<!logic>
!observer = !simulation.observer<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  native.closed_executable, native.debug_timing, native.explain_scheduler,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @assertion_storage {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !logic design
    simulation.storage.decl 2 in 0 : !logic design
    simulation.net.decl 0 in 0 : !logic design
    simulation.driver.decl 0 in 0 drives 0 : !logic design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 fork hierarchy "cancel" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "disabled" <{internal}>
    simulation.code_unit.decl 5 in 0 continuous hierarchy "drive"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "first"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "second"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clock
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %reset = simulation.context.net %ctx[0] : !net
      %driver = simulation.context.driver %ctx[0] : !driver
      %drive = simulation.spawn @drive(%ctx, %clk, %driver) : !ctx, !clock, !driver -> !simulation.process
      %first = simulation.spawn @first(%ctx, %reset, %a) : !ctx, !net, !ref -> !simulation.process
      %second = simulation.spawn @second(%ctx, %reset, %b) : !ctx, !net, !ref -> !simulation.process
      %clock = simulation.spawn @clock(%ctx, %clk) : !ctx, !clock -> !simulation.process
      %cancel = simulation.spawn @cancel(%ctx, %a, %b) : !ctx, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !clock -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !clock
      cf.br ^wait
    }
    simulation.func private @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %driver: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^drive
    ^drive:
      %bits = simulation.ref.load %source : !clock -> i1
      %value = simulation.logic.from_bits %bits : i1 -> !logic
      simulation.driver.drive %driver = %value : !driver, !logic
      simulation.suspend.change %source to ^drive : !clock
    }
    simulation.func private @first(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %target: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      cf.br ^copy
    ^copy:
      %value = simulation.net.read %source : !net -> !logic
      simulation.ref.store %value to %target : !logic, !ref
      simulation.suspend.change %source to ^copy : !net
    }
    simulation.func private @second(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %target: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> {
      cf.br ^copy
    ^copy:
      %value = simulation.net.read %source : !net -> !logic
      simulation.ref.store %value to %target {schedule.eval.nba_equivalent_store} : !logic, !ref loc("late.sv":8:5)
      simulation.suspend.change %source to ^copy : !net
    }
    simulation.func private @cancel(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      cf.br ^wait
    ^wait:
      %observer = simulation.observer.bind @disabled values(%a, %b, %a, %b : !ref, !ref, !ref, !ref) captures 2 : !observer
      %true = arith.constant true
      simulation.suspend.observe %observer, %true conditions 0 edges [1] indices [-1] to ^resume
          <{resume_region = 2 : i32}> {schedule.concurrent_cancel_level_true} : !observer, i1
    ^resume:
      cf.br ^wait
    }
    simulation.func private @disabled(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel_observer, schedule.detached_controls,
                    schedule.observer_four_state = false, schedule.observer_width = 1 : i32,
                    simulation.observer_result = 2 : i32} {
      %x = simulation.ref.load %a : !ref -> !logic
      %y = simulation.ref.load %b : !ref -> !logic
      %differ = simulation.logic.compare case_ne %x, %y : (!logic, !logic) -> i1
      simulation.return %differ : i1
    }
  }
}

// -----

// A predicate that reads no signal gives nothing to report.
// CHECK-NOT: remark:
// CHECK: talos eval assertion inputs: roots=0 forwarded=0

!ctx = !simulation.context
!ref = !simulation.ref<!simulation.logic<1>>
!clock = !simulation.ref<i1>
!logic = !simulation.logic<1>
!net = !simulation.net<!logic>
!driver = !simulation.driver<!logic>
!observer = !simulation.observer<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  native.closed_executable, native.debug_timing, native.explain_scheduler,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @assertion_storage {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !logic design
    simulation.storage.decl 2 in 0 : !logic design
    simulation.net.decl 0 in 0 : !logic design
    simulation.driver.decl 0 in 0 drives 0 : !logic design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 fork hierarchy "cancel" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "disabled" <{internal}>
    simulation.code_unit.decl 5 in 0 continuous hierarchy "drive"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "first"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "second"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clock
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %reset = simulation.context.net %ctx[0] : !net
      %driver = simulation.context.driver %ctx[0] : !driver
      %drive = simulation.spawn @drive(%ctx, %clk, %driver) : !ctx, !clock, !driver -> !simulation.process
      %first = simulation.spawn @first(%ctx, %reset, %a) : !ctx, !net, !ref -> !simulation.process
      %second = simulation.spawn @second(%ctx, %reset, %b) : !ctx, !net, !ref -> !simulation.process
      %clock = simulation.spawn @clock(%ctx, %clk) : !ctx, !clock -> !simulation.process
      %cancel = simulation.spawn @cancel(%ctx, %a, %b) : !ctx, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !clock -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !clock
      cf.br ^wait
    }
    simulation.func private @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %driver: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^drive
    ^drive:
      %bits = simulation.ref.load %source : !clock -> i1
      %value = simulation.logic.from_bits %bits : i1 -> !logic
      simulation.driver.drive %driver = %value : !driver, !logic
      simulation.suspend.change %source to ^drive : !clock
    }
    simulation.func private @first(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %target: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      cf.br ^copy
    ^copy:
      %value = simulation.net.read %source : !net -> !logic
      simulation.ref.store %value to %target : !logic, !ref
      simulation.suspend.change %source to ^copy : !net
    }
    simulation.func private @second(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %target: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> {
      cf.br ^copy
    ^copy:
      %value = simulation.net.read %source : !net -> !logic
      simulation.ref.store %value to %target : !logic, !ref
      simulation.suspend.change %source to ^copy : !net
    }
    simulation.func private @cancel(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      cf.br ^wait
    ^wait:
      %observer = simulation.observer.bind @disabled values(%a, %b, %a, %b : !ref, !ref, !ref, !ref) captures 2 : !observer
      %true = arith.constant true
      simulation.suspend.observe %observer, %true conditions 0 edges [1] indices [-1] to ^resume
          <{resume_region = 2 : i32}> {schedule.concurrent_cancel_level_true} : !observer, i1
    ^resume:
      cf.br ^wait
    }
    simulation.func private @disabled(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel_observer, schedule.detached_controls,
                    schedule.observer_four_state = false, schedule.observer_width = 1 : i32,
                    simulation.observer_result = 2 : i32} {
      %differ = arith.constant false
      simulation.return %differ : i1
    }
  }
}
