// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,test-talos-waiter-load{follows=true}))' -o /dev/null 2>&1 | FileCheck %s

// Which processes a clock edge can lead to. Only a proof of the contrary counts
// (IEEE 1800-2023 9.2.1, 9.4.1, 9.4.2).
// CHECK: @root: follows no clock
// The clock and a computed delay wait for time only.
// CHECK-NEXT: @clock: follows no clock
// CHECK-NEXT: @timeout: follows no clock
// CHECK-NEXT: @on_edge: may follow a clock
// Through the register that @on_edge writes, and a copy of that.
// CHECK-NEXT: @copy: may follow a clock
// CHECK-NEXT: @on_copy: may follow a clock
// Only @timeout writes what these wait for, whatever its type and width.
// CHECK-NEXT: @on_reset: follows no clock
// CHECK-NEXT: @on_word: follows no clock
// CHECK-NEXT: @on_wide: follows no clock
// CHECK-NEXT: @on_struct: follows no clock
// CHECK-NEXT: @on_array: follows no clock
// CHECK-NEXT: @on_real: follows no clock
// CHECK-NEXT: @on_list: follows no clock
// One signal of the list is enough.
// CHECK-NEXT: @on_mixed: may follow a clock
// An initial procedure outside of a loop passes a clock wait once.
// CHECK-NEXT: @once: follows no clock
// CHECK-NEXT: @repeats: may follow a clock
// A timer that recurs could run as often as a clock does.
// CHECK-NEXT: @timer: follows no clock
// CHECK-NEXT: @on_timer: may follow a clock
// Nothing is known about named events.
// CHECK-NEXT: @on_event: may follow a clock
// A net follows what its driver reads.
// CHECK-NEXT: @drive: may follow a clock
// CHECK-NEXT: @drive_quiet: follows no clock
// CHECK-NEXT: @on_net: may follow a clock
// CHECK-NEXT: @on_quiet_net: follows no clock

!bit = !simulation.ref<i1>
!word = !simulation.ref<!simulation.logic<8>>
!wide = !simulation.ref<!simulation.packed_array<199 : 0 x !simulation.logic<1>>>
!pair = !simulation.packed_struct<[#simulation.field<name = "a", type = i5, ordinal = 0, packedOffset = 4>, #simulation.field<name = "b", type = !simulation.logic<4>, ordinal = 1, packedOffset = 0>]>
!array = !simulation.unpacked_array<0 : 2 x !simulation.logic<8>>
!net = !simulation.net<i1>
!driver = !simulation.driver<i1>
module {
  simulation.design @follows {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : !simulation.logic<8> design
    simulation.storage.decl 5 in 0 : !simulation.packed_array<199 : 0 x !simulation.logic<1>> design
    simulation.storage.decl 6 in 0 : i1 design
    simulation.storage.decl 7 in 0 : !simulation.event design
    simulation.storage.decl 8 in 0 : !pair design
    simulation.storage.decl 9 in 0 : !array design
    simulation.storage.decl 10 in 0 : f64 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.net.decl 1 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.driver.decl 1 in 0 drives 1 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "timeout"
    simulation.code_unit.decl 4 in 0 always hierarchy "on_edge"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "copy"
    simulation.code_unit.decl 6 in 0 always hierarchy "on_copy"
    simulation.code_unit.decl 7 in 0 always hierarchy "on_reset"
    simulation.code_unit.decl 8 in 0 always hierarchy "on_word"
    simulation.code_unit.decl 9 in 0 always hierarchy "on_wide"
    simulation.code_unit.decl 10 in 0 always hierarchy "on_list"
    simulation.code_unit.decl 11 in 0 always hierarchy "on_mixed"
    simulation.code_unit.decl 12 in 0 initial hierarchy "once"
    simulation.code_unit.decl 13 in 0 initial hierarchy "repeats"
    simulation.code_unit.decl 14 in 0 always hierarchy "timer"
    simulation.code_unit.decl 15 in 0 always hierarchy "on_timer"
    simulation.code_unit.decl 16 in 0 always hierarchy "on_event"
    simulation.code_unit.decl 17 in 0 always hierarchy "on_struct"
    simulation.code_unit.decl 18 in 0 always hierarchy "on_array"
    simulation.code_unit.decl 19 in 0 always hierarchy "on_real"
    simulation.code_unit.decl 20 in 0 continuous hierarchy "drive"
    simulation.code_unit.decl 21 in 0 continuous hierarchy "drive_quiet"
    simulation.code_unit.decl 22 in 0 always hierarchy "on_net"
    simulation.code_unit.decl 23 in 0 always hierarchy "on_quiet_net"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @clock(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @timeout(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @on_edge(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @copy(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @on_copy(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @on_reset(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @on_word(%ctx) : !simulation.context -> !simulation.process
      %p7 = simulation.spawn @on_wide(%ctx) : !simulation.context -> !simulation.process
      %p8 = simulation.spawn @on_list(%ctx) : !simulation.context -> !simulation.process
      %p9 = simulation.spawn @on_mixed(%ctx) : !simulation.context -> !simulation.process
      %p10 = simulation.spawn @once(%ctx) : !simulation.context -> !simulation.process
      %p11 = simulation.spawn @repeats(%ctx) : !simulation.context -> !simulation.process
      %p12 = simulation.spawn @timer(%ctx) : !simulation.context -> !simulation.process
      %p13 = simulation.spawn @on_timer(%ctx) : !simulation.context -> !simulation.process
      %p14 = simulation.spawn @on_event(%ctx) : !simulation.context -> !simulation.process
      %p15 = simulation.spawn @on_struct(%ctx) : !simulation.context -> !simulation.process
      %p16 = simulation.spawn @on_array(%ctx) : !simulation.context -> !simulation.process
      %p17 = simulation.spawn @on_real(%ctx) : !simulation.context -> !simulation.process
      %p18 = simulation.spawn @drive(%ctx) : !simulation.context -> !simulation.process
      %p19 = simulation.spawn @drive_quiet(%ctx) : !simulation.context -> !simulation.process
      %p20 = simulation.spawn @on_net(%ctx) : !simulation.context -> !simulation.process
      %p21 = simulation.spawn @on_quiet_net(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @timeout(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %reset = simulation.context.storage %ctx[3] : !bit
      %word = simulation.context.storage %ctx[4] : !word
      %wide = simulation.context.storage %ctx[5] : !wide
      %now = simulation.time.now %ctx
      %delay = simulation.time.scale %now by 1 signed = false : i64
      simulation.suspend.delay %delay to ^end
    ^end:
      %true = arith.constant true
      simulation.ref.store %true to %reset : i1, !bit
      %byte = simulation.ref.load %word : !word -> !simulation.logic<8>
      simulation.ref.store %byte to %word : !simulation.logic<8>, !word
      %all = simulation.ref.load %wide : !wide -> !simulation.packed_array<199 : 0 x !simulation.logic<1>>
      simulation.ref.store %all to %wide : !simulation.packed_array<199 : 0 x !simulation.logic<1>>, !wide
      %pair = simulation.context.storage %ctx[8] : !simulation.ref<!pair>
      %pair_value = simulation.ref.load %pair : !simulation.ref<!pair> -> !pair
      simulation.ref.store %pair_value to %pair : !pair, !simulation.ref<!pair>
      %array = simulation.context.storage %ctx[9] : !simulation.ref<!array>
      %array_value = simulation.ref.load %array : !simulation.ref<!array> -> !array
      simulation.ref.store %array_value to %array : !array, !simulation.ref<!array>
      %real = simulation.context.storage %ctx[10] : !simulation.ref<f64>
      %real_value = simulation.ref.load %real : !simulation.ref<f64> -> f64
      simulation.ref.store %real_value to %real : f64, !simulation.ref<f64>
      simulation.return
    }
    simulation.func private @on_edge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^work : !bit
    ^work:
      %old = simulation.ref.load %q : !bit -> i1
      simulation.nba.enqueue %old to %q : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func private @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %q = simulation.context.storage %ctx[1] : !bit
      %c = simulation.context.storage %ctx[2] : !bit
      cf.br ^work
    ^work:
      %value = simulation.ref.load %q : !bit -> i1
      simulation.ref.store %value to %c : i1, !bit
      simulation.suspend.change %q to ^work : !bit
    }
    simulation.func private @on_copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %c = simulation.context.storage %ctx[2] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.change %c to ^wait : !bit
    }
    simulation.func private @on_reset(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      %reset = simulation.context.storage %ctx[3] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %reset to ^wait : !bit
    }
    simulation.func private @on_word(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      %word = simulation.context.storage %ctx[4] : !word
      cf.br ^wait
    ^wait:
      simulation.suspend.change %word to ^wait : !word
    }
    simulation.func private @on_wide(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 9 : i64}> {
      %wide = simulation.context.storage %ctx[5] : !wide
      cf.br ^wait
    ^wait:
      simulation.suspend.change %wide to ^wait : !wide
    }
    simulation.func private @on_struct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 17 : i64}> {
      %value = simulation.context.storage %ctx[8] : !simulation.ref<!pair>
      cf.br ^wait
    ^wait:
      simulation.suspend.change %value to ^wait : !simulation.ref<!pair>
    }
    simulation.func private @on_array(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 18 : i64}> {
      %value = simulation.context.storage %ctx[9] : !simulation.ref<!array>
      cf.br ^wait
    ^wait:
      simulation.suspend.change %value to ^wait : !simulation.ref<!array>
    }
    simulation.func private @on_real(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 19 : i64}> {
      %value = simulation.context.storage %ctx[10] : !simulation.ref<f64>
      cf.br ^wait
    ^wait:
      simulation.suspend.change %value to ^wait : !simulation.ref<f64>
    }
    simulation.func private @on_list(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 10 : i64}> {
      %reset = simulation.context.storage %ctx[3] : !bit
      %word = simulation.context.storage %ctx[4] : !word
      cf.br ^wait
    ^wait:
      simulation.suspend.any %reset, %word edges [0, 0] to ^wait : !bit, !word
    }
    simulation.func private @on_mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      %reset = simulation.context.storage %ctx[3] : !bit
      %c = simulation.context.storage %ctx[2] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.any %reset, %c edges [0, 0] to ^wait : !bit, !bit
    }
    simulation.func private @once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 12 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      simulation.suspend.edge posedge %clk to ^end : !bit
    ^end:
      simulation.return
    }
    simulation.func private @repeats(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 13 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^wait : !bit
    }
    simulation.func private @timer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 14 : i64}> {
      %tick = simulation.context.storage %ctx[6] : !bit
      cf.br ^wait
    ^wait:
      %now = simulation.time.now %ctx
      %delay = simulation.time.scale %now by 1 signed = false : i64
      simulation.suspend.delay %delay to ^work
    ^work:
      %old = simulation.ref.load %tick : !bit -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %tick : i1, !bit
      cf.br ^wait
    }
    simulation.func private @on_timer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 15 : i64}> {
      %tick = simulation.context.storage %ctx[6] : !bit
      cf.br ^wait
    ^wait:
      simulation.suspend.change %tick to ^wait : !bit
    }
    simulation.func private @on_event(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 16 : i64}> {
      %event = simulation.context.storage %ctx[7] : !simulation.ref<!simulation.event>
      cf.br ^wait
    ^wait:
      %value = simulation.ref.load %event : !simulation.ref<!simulation.event> -> !simulation.event
      simulation.suspend.event %value to ^wait
    }
    simulation.func private @drive(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 20 : i64}> {
      %in = simulation.context.storage %ctx[1] : !bit
      %out = simulation.context.driver %ctx[0] : !driver
      cf.br ^work
    ^work:
      %value = simulation.ref.load %in : !bit -> i1
      simulation.driver.drive %out = %value : !driver, i1
      simulation.suspend.change %in to ^work : !bit
    }
    simulation.func private @drive_quiet(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 21 : i64}> {
      %in = simulation.context.storage %ctx[3] : !bit
      %out = simulation.context.driver %ctx[1] : !driver
      cf.br ^work
    ^work:
      %value = simulation.ref.load %in : !bit -> i1
      simulation.driver.drive %out = %value : !driver, i1
      simulation.suspend.change %in to ^work : !bit
    }
    simulation.func private @on_net(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 22 : i64}> {
      %net = simulation.context.net %ctx[0] : !net
      cf.br ^wait
    ^wait:
      simulation.suspend.change %net to ^wait : !net
    }
    simulation.func private @on_quiet_net(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 23 : i64}> {
      %net = simulation.context.net %ctx[1] : !net
      cf.br ^wait
    ^wait:
      simulation.suspend.change %net to ^wait : !net
    }
  }
}
