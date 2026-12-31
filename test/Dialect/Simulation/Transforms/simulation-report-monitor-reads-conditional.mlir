// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: reads on conditional branches stay in the
// monitor's primary observer rather than creating a secondary conditional
// observer, and conditional $sampled reads report their live sources
// unconditionally before simulation.monitor.changed.

!ctx = !simulation.context
!int = !simulation.ref<i32>
!bit = !simulation.ref<i1>
!arg = !simulation.argument_ref<i32>
!run = !simulation.observer<i1>

module {
  simulation.design @conditional_reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "branch_monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "branch_monitor.$monitor" <{internal}>
    simulation.code_unit.decl 3 in 0 function hierarchy "pick"
    simulation.code_unit.decl 4 in 0 fork hierarchy "sampled_branch_monitor" <{internal}>
    simulation.code_unit.decl 5 in 0 observer hierarchy "sampled_branch_monitor.$monitor" <{internal}>

    // CHECK-LABEL: simulation.func private @branch_monitor
    // CHECK-SAME: %[[SW:[a-z0-9]+]]: !simulation.ref<i1>
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-SAME: %[[Y:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.monitor.read signal
    // CHECK: %[[ONE:.*]] = simulation.observer.bind @branch_monitor.$monitor values(%[[SW]], %[[X]], %[[Y]] : !simulation.ref<i1>, !simulation.ref<i32>, !simulation.ref<i32>) captures 0
    // CHECK: simulation.suspend.observe %[[ONE]], %{{.*}} conditions 0 edges [0] indices [-1]
    simulation.func private @branch_monitor(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %sw: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      cf.br ^loop
    ^loop:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^eval, ^done
    ^eval:
      %v = simulation.call @pick(%ctx, %sw, %x, %y) : (!ctx, !bit, !int, !int) -> i32
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @branch_monitor.$monitor values(%sw, %x, %y : !bit, !int, !int) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !run, i1
    ^done:
      simulation.return
    }

    simulation.func private @branch_monitor.$monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    // CHECK-LABEL: simulation.func private @pick
    // CHECK-NOT: simulation.monitor.read
    simulation.func private @pick(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %sw: !bit {simulation.capture_kind = 1 : i32},
        %x: !int {simulation.capture_kind = 1 : i32},
        %y: !int {simulation.capture_kind = 1 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %cond = simulation.ref.load %sw : !bit -> i1
      cf.cond_br %cond, ^then, ^else
    ^then:
      %yv = simulation.ref.load %y : !int -> i32
      simulation.return %yv : i32
    ^else:
      %xv = simulation.ref.load %x : !int -> i32
      simulation.return %xv : i32
    }

    // CHECK-NOT: @sampled_branch_monitor.$monitor_conditional
    // CHECK-LABEL: simulation.func private @sampled_branch_monitor
    // CHECK: ^bb{{[0-9]+}}(%{{.*}}: i32):
    // CHECK: %[[SAMP:.*]] = simulation.context.storage %{{.*}}[2] : !simulation.ref<i32>
    // CHECK: simulation.monitor.read sampled %[[SAMP]] : !simulation.ref<i32>
    // CHECK-NEXT: simulation.monitor.changed
    // CHECK: simulation.observer.bind @sampled_branch_monitor.$monitor values(%{{.*}}, %{{.*}}, %{{.*}} : !simulation.argument_ref<i32>, !simulation.ref<i1>, !simulation.ref<i32>) captures 1
    simulation.func private @sampled_branch_monitor(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %cap: !arg {simulation.capture_kind = 1 : i32},
        %sw: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %y: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %c0 = arith.constant 0 : i32
      cf.br ^loop
    ^loop:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^eval, ^done
    ^eval:
      %cond = simulation.ref.load %sw : !bit -> i1
      cf.cond_br %cond, ^then, ^join(%c0 : i32)
    ^then:
      %yv = simulation.assert.sampled_read %ctx from %y : (!ctx, !int) -> i32
      cf.br ^join(%yv : i32)
    ^join(%res: i32):
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @sampled_branch_monitor.$monitor values(%cap, %sw, %y : !arg, !bit, !int) captures 1 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !run, i1
    ^done:
      simulation.return
    }

    simulation.func private @sampled_branch_monitor.$monitor(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %cap: !arg {simulation.capture_kind = 1 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }
  }
}
