// RUN: timeout 600 talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' -o /dev/null 2>&1 | FileCheck %s
// RUN: timeout 600 talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' -o /dev/null 2>&1 | FileCheck %s

// The clock writes storage 0, independently of the whole-wire drive of net 0.
// CHECK: talos eval runtime-calendar eligibility: island=1 exact=1 observers=1 {{.*}} eligible=1
// CHECK: talos eval assertion inputs: roots=1 forwarded=1

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!logic = !simulation.logic<1>
!net = !simulation.net<!logic>
!driver = !simulation.driver<!logic>
!observer = !simulation.observer<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  native.closed_executable, native.debug_timing,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @assertion_net {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.net.decl 0 in 0 : !logic design
    simulation.driver.decl 0 in 0 drives 0 : !logic design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 fork hierarchy "cancel" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "disabled" <{internal}>

    simulation.code_unit.decl 5 in 0 continuous hierarchy "copy"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %reset = simulation.context.net %ctx[0] : !net
      %driver = simulation.context.driver %ctx[0] : !driver
      %forward = simulation.spawn @copy(%ctx, %clk, %driver) : !ctx, !ref, !driver -> !simulation.process
      %clock = simulation.spawn @clock(%ctx, %clk) : !ctx, !ref -> !simulation.process
      %cancel = simulation.spawn @cancel(%ctx, %reset) : !ctx, !net -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func private @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %source: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %driver: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^drive
    ^drive:
      %bits = simulation.ref.load %source : !ref -> i1
      %value = simulation.logic.from_bits %bits : i1 -> !logic
      simulation.driver.drive %driver = %value : !driver, !logic
      simulation.suspend.change %source to ^drive : !ref
    }
    simulation.func private @cancel(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %reset: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      cf.br ^wait
    ^wait:
      %observer = simulation.observer.bind @disabled values(%reset, %reset : !net, !net) captures 1 : !observer
      %true = arith.constant true
      simulation.suspend.observe %observer, %true conditions 0 edges [1] indices [-1] to ^resume
          <{resume_region = 2 : i32}> {schedule.concurrent_cancel_level_true} : !observer, i1
    ^resume:
      cf.br ^wait
    }
    simulation.func private @disabled(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %reset: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.concurrent_cancel_observer, schedule.detached_controls,
                    schedule.observer_four_state = false, schedule.observer_width = 1 : i32,
                    simulation.observer_result = 2 : i32} {
      %zero = simulation.logic.constant false, false : !logic
      %value = simulation.net.read %reset : !net -> !logic
      %disabled = simulation.logic.compare case_eq %value, %zero : (!logic, !logic) -> i1
      simulation.return %disabled : i1
    }
  }
}
