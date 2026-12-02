// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s
// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=read' | FileCheck %s

// RSD's clock generator reads its reset through an input port. Under
// --vpi=read the port is not aliased to its source variable, so the reset
// stays a net. Reading it does not change when the source runs: the private
// clock resumes the source in the same time step's Active region as the
// delay did, and Active region events "can be processed in any order" (IEEE
// 1800-2023 4.4.2.2).
// CHECK: simulation.spawn @__talos_periodic_tick_
// CHECK-LABEL: simulation.func private @clock
// CHECK-SAME: %[[RESET:[a-z0-9]+]]: !simulation.net<!simulation.logic<1>>
// CHECK-SAME: schedule.periodic_control
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.edge both
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.edge both
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.net.read %[[RESET]]
// CHECK-NEXT: simulation.logic.compare eq
// CHECK-NEXT: simulation.logic.is_true
// CHECK-NEXT: cf.cond_br
// CHECK-LABEL: simulation.func private @__talos_periodic_tick_
// CHECK: simulation.time.constant 8
// CHECK: simulation.suspend.delay

module attributes {native.readable_eval_state, schedule.native_scheduler = 3 : i32} {
  simulation.design @net_reset_clock {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<32> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %reset = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<1>>
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %cycle = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<32>>
      %p = simulation.spawn @clock(%ctx, %reset, %clk, %cycle) : !simulation.context, !simulation.net<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<32>> -> !simulation.process
      simulation.return
    }
    // initial begin
    //   clk <= 0;
    //   forever begin
    //     #8 clk <= 0;
    //     #8 clk <= 1;
    //     if (rstOut == 0) cycle += 1;
    //   end
    // end
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %reset: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %cycle: !simulation.ref<!simulation.logic<32>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 1 : i32, home_region = 2 : i32}> {
      %low = simulation.logic.constant false, false : !simulation.logic<1>
      simulation.nba.enqueue %low to %clk : (!simulation.logic<1>, !simulation.ref<!simulation.logic<1>>) -> ()
      cf.br ^wait_low
    ^wait_low:
      %period0 = simulation.time.constant 8
      simulation.suspend.delay %period0 to ^fall <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^fall:
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      simulation.nba.enqueue %zero to %clk : (!simulation.logic<1>, !simulation.ref<!simulation.logic<1>>) -> ()
      %period1 = simulation.time.constant 8
      simulation.suspend.delay %period1 to ^rise <{site = #schedule.continuation<id = 2>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^rise:
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.nba.enqueue %one to %clk : (!simulation.logic<1>, !simulation.ref<!simulation.logic<1>>) -> ()
      %rst = simulation.net.read %reset : !simulation.net<!simulation.logic<1>> -> !simulation.logic<1>
      %released = simulation.logic.compare eq %rst, %zero : (!simulation.logic<1>, !simulation.logic<1>) -> !simulation.logic<1>
      %count = simulation.logic.is_true %released : !simulation.logic<1>
      cf.cond_br %count, ^tick, ^wait_low
    ^tick:
      %old = simulation.ref.load %cycle : !simulation.ref<!simulation.logic<32>> -> !simulation.logic<32>
      %step = simulation.logic.constant 1 : i32, 0 : i32 : !simulation.logic<32>
      %new = simulation.logic.binary add %old, %step : !simulation.logic<32>
      simulation.ref.store %new to %cycle : !simulation.logic<32>, !simulation.ref<!simulation.logic<32>>
      cf.br ^wait_low
    }
  }
}
