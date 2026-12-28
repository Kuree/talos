// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(test-talos-simulation-schedule-analysis)' \
// RUN:   2>&1 | FileCheck %s

// Blocks that a pass appends or marks after the graph was derived are no
// compute fragments. bb1 pins the captures of an observer, also once it
// releases one of them, so fragment 1 is bb2 and fragment 2 is bb3. bb4
// follows the last fragment. A process that resumes in bb1 or bb4 resumes for
// the fragment that the block leads to, and has its rank.
// CHECK: schedule @forwarding
// CHECK-NEXT: func @waiter entry=0
// CHECK-NEXT: bb0 rank=0
// CHECK-NEXT: bb1 rank=1
// CHECK-NEXT: bb2 rank=1
// CHECK-NEXT: bb3 rank=2
// CHECK-NEXT: bb4 rank=2

!ctx = !simulation.context
!bit = !simulation.ref<i1>
module {
  simulation.design @forwarding <{
    compute_graph = #schedule.graph<
      version = 1, vpi = off, workers = 1,
      nodes = [
        #schedule.fragment<id = 0, function = @waiter, block = 0,
          region = active, action = suspend_change, tier = native, cost = 0,
          lane = 0, twoState = true, effects = []>,
        #schedule.fragment<id = 1, function = @waiter, block = 1,
          region = active, action = suspend_change, tier = native, cost = 0,
          lane = 0, twoState = true, effects = []>,
        #schedule.fragment<id = 2, function = @waiter, block = 2,
          region = active, action = terminate, tier = native, cost = 0,
          lane = 0, twoState = true, effects = []>
      ],
      edges = [],
      regions = [
        #schedule.region<kind = active, groups = [
          #schedule.group<fragments = [0], schedule = acyclic, feedback = []>,
          #schedule.group<fragments = [1], schedule = acyclic, feedback = []>,
          #schedule.group<fragments = [2], schedule = acyclic, feedback = []>
        ]>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>
      ]>
  }> {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "waiter"
    simulation.func @waiter(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !bit
      %false = arith.constant false
      %k = simulation.ref.alloc %false : i1 -> !bit
      simulation.suspend.change %a to ^bridge : !bit
    ^bridge:
      simulation.ref.release_owner %k : !bit
      cf.br ^again {schedule.observer_capture_bridge}
    ^again:
      simulation.suspend.change %a to ^release : !bit
    ^last:
      simulation.return
    ^release:
      cf.br ^last
    }
  }
}
