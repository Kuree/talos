// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3, 21.3.3: only a %v conversion reads a net's
// strength. Static non-%v conversions do not report strength, and a dynamic
// format reports strength at run time only when %v executes.

!ctx = !simulation.context
!net = !simulation.net<!simulation.logic<1>>
!str = !simulation.string
!run = !simulation.observer<i1>

module {
  simulation.design @strength_formats {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.storage.decl 0 in 0 : !str design
    simulation.code_unit.decl 1 in 0 fork hierarchy "mon" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>

    // CHECK-LABEL: simulation.func private @mon
    simulation.func private @mon(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %stdout = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      // CHECK: %[[W0:.*]] = simulation.context.net %{{.*}}[0]
      // CHECK: %[[W1:.*]] = simulation.context.net %{{.*}}[1]
      %w0 = simulation.context.net %ctx[0] : !net
      %w1 = simulation.context.net %ctx[1] : !net
      %v0 = simulation.net.read %w0 : !net -> !simulation.logic<1>
      %v1 = simulation.net.read %w1 : !net -> !simulation.logic<1>
      %fref = simulation.context.storage %ctx[0] : !simulation.ref<!str>
      %dyn = simulation.ref.load %fref : !simulation.ref<!str> -> !str

      // CHECK-NOT: simulation.monitor.read strength
      // CHECK: simulation.string.output_format
      %fb = simulation.bytes.constant "%b"
      %s0 = simulation.string.output_format %ctx(%fb, %v0, %w0) radix = <decimal> flags = [32, 2048] : !simulation.bytes, !simulation.logic<1>, !net

      // CHECK: simulation.monitor.read strength %[[W1]] :
      // CHECK-NOT: simulation.monitor.read strength
      // CHECK-NEXT: simulation.string.output_format
      %fbv = simulation.bytes.constant "%b %v"
      %s1 = simulation.string.output_format %ctx(%fbv, %v0, %w0, %v1, %w1) radix = <decimal> flags = [32, 2048, 2048] : !simulation.bytes, !simulation.logic<1>, !net, !simulation.logic<1>, !net

      // Dynamic format: runtime reports strength only if %v actually runs.
      // CHECK-NOT: simulation.monitor.read strength
      // CHECK: simulation.string.output_format
      %s2 = simulation.string.output_format %ctx(%dyn, %v0, %w0) radix = <decimal> flags = [40, 2048] : !str, !simulation.logic<1>, !net

      // Display with %b does not report strength; display with %v does.
      // CHECK-NOT: simulation.monitor.read strength
      // CHECK: simulation.display
      simulation.display %ctx to %stdout(%fb, %v0, %w0) newline = true radix = <decimal> flags = [0, 2048] : !simulation.bytes, !simulation.logic<1>, !net
      // CHECK: simulation.monitor.read strength %[[W0]] :
      // CHECK-NEXT: simulation.display
      %fv = simulation.bytes.constant "%0v"
      simulation.display %ctx to %stdout(%fv, %v0, %w0) newline = true radix = <decimal> flags = [0, 2048] : !simulation.bytes, !simulation.logic<1>, !net

      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%w0, %w1, %fref : !net, !net, !simulation.ref<!str>) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 2 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }
  }
}
