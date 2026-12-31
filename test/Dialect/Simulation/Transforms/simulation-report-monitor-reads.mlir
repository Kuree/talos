// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.3: the wait of a monitor names the variables and nets that
// its arguments read, also in the functions that it calls. The evaluation
// reports the rest: a signal that only a virtual interface selects (25.9), a net
// with a strength that its value does not decide (21.2.1.4), sampled values
// (16.5.1), objects, and the time. The time in a display alone is no such value.

!ctx = !simulation.context
!int = !simulation.ref<i32>
!net = !simulation.net<!simulation.logic<1>>
!run = !simulation.observer<i1>

module {
  simulation.design @reports {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design {simulation.value_sets_strength}
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 fork hierarchy "plain" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "reads" <{internal}>
    simulation.code_unit.decl 4 in 0 function hierarchy "now"
    simulation.code_unit.decl 5 in 0 function hierarchy "outer"
    simulation.code_unit.decl 6 in 0 function hierarchy "inner"

    // CHECK-LABEL: simulation.func private @monitor
    simulation.func private @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %d = arith.constant 1 : i32
      %cell = simulation.ref.alloc %d : i32 -> !int
      cf.br ^wait
    ^wait:
      // CHECK: %[[Y:.*]] = simulation.context.storage %{{.*}}[1]
      // CHECK: %[[FREE:.*]] = simulation.context.net %{{.*}}[0]
      %y = simulation.context.storage %ctx[1] : !int
      %free = simulation.context.net %ctx[0] : !net
      %fixed = simulation.context.net %ctx[1] : !net
      // CHECK-NOT: simulation.monitor.read signal
      // CHECK: simulation.ref.load
      %a = simulation.ref.load %x : !int -> i32
      // CHECK: simulation.monitor.read signal %[[Y]] :
      // CHECK-NEXT: simulation.ref.load %[[Y]]
      %b = simulation.ref.load %y : !int -> i32
      // CHECK: simulation.monitor.read strength %[[FREE]] :
      // CHECK-NEXT: simulation.string.output_format
      %format = simulation.bytes.constant "%v %v"
      %free_value = simulation.net.read %free : !net -> !simulation.logic<1>
      %fixed_value = simulation.net.read %fixed : !net -> !simulation.logic<1>
      %text = simulation.string.output_format %ctx(%format, %free_value, %free, %fixed_value, %fixed) radix = <decimal> flags = [32, 2048, 2048] : !simulation.bytes, !simulation.logic<1>, !net, !simulation.logic<1>, !net
      // CHECK-NOT: simulation.monitor.read strength
      // CHECK: simulation.monitor.read sampled
      // CHECK-NEXT: simulation.assert.sampled_read
      %c = simulation.assert.sampled_read %ctx from %x : (!ctx, !int) -> i32
      %t = simulation.call @now(%ctx) : (!ctx) -> i32
      // CHECK: simulation.monitor.read time
      // CHECK-NEXT: simulation.monitor.changed
      %changed = simulation.monitor.changed
      // CHECK-NOT: simulation.monitor.read
      // CHECK: simulation.ref.load
      %last = simulation.ref.load %cell : !int -> i32
      %one = simulation.observer.bind @reads values(%x : !int) captures 0 : !run
      %two = simulation.observer.bind @reads values(%y : !int) captures 0 : !run
      simulation.suspend.observe %one, %two, %false, %false conditions 0 edges [0, 0] indices [-1, -1] to ^wait <{resume_region = 16 : i32}> : !run, !run, i1, i1
    }

    // The functions read storage 2, net 0 or net 1, and an object.
    // CHECK-LABEL: simulation.func private @plain
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.monitor.read
    // CHECK-DAG: %[[VARIABLE:.*]] = simulation.context.storage %{{.*}}[2]
    // CHECK-DAG: %[[NET0:.*]] = simulation.context.net %{{.*}}[0]
    // CHECK-DAG: %[[NET1:.*]] = simulation.context.net %{{.*}}[1]
    // CHECK-DAG: %[[NULL:.*]] = simulation.managed.watch.null
    // CHECK: simulation.observer.bind @reads values(%[[X]], %[[VARIABLE]], %[[NET0]], %[[NET1]], %[[NULL]] :
    // CHECK: simulation.suspend.observe
    simulation.func private @plain(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %d = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      %a = simulation.ref.load %x : !int -> i32
      %b = simulation.call @outer(%ctx) : (!ctx) -> i32
      %changed = simulation.monitor.changed
      %t = simulation.time.now %ctx
      simulation.display %ctx to %d(%t) newline = true radix = <decimal> flags = [0] : i64
      %one = simulation.observer.bind @reads values(%x : !int) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    simulation.func private @now(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %t = simulation.time.now %ctx
      %i = arith.trunci %t : i64 to i32
      simulation.return %i : i32
    }

    simulation.func private @outer(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %b = simulation.call @inner(%ctx) : (!ctx) -> i32
      simulation.return %b : i32
    }

    // CHECK-LABEL: simulation.func private @inner
    // CHECK-NOT: simulation.monitor.read
    simulation.func private @inner(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %y = simulation.context.storage %ctx[2] : !int
      %first = simulation.context.net %ctx[0] : !net
      %second = simulation.context.net %ctx[1] : !net
      %b = simulation.ref.load %y : !int -> i32
      %zero = arith.constant 0 : i32
      %which = arith.cmpi eq, %b, %zero : i32
      %net = arith.select %which, %first, %second : !net
      %n = simulation.net.read %net : !net -> !simulation.logic<1>
      %object = simulation.managed.watch.null
      simulation.observer.managed_read %ctx, %object
      simulation.return %b : i32
    }
  }
}
