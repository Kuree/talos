// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,test-talos-waiter-load{follows=true}))' -o /dev/null 2>&1 | FileCheck %s

// Which processes a clock edge can lead to; only a proof of the contrary counts
// (IEEE 1800-2023 9.2.1, 9.4.1, 9.4.2).
// CHECK: @root: follows no clock
// Clock and one-shot computed delay wait for time only.
// CHECK-NEXT: @clock: follows no clock
// CHECK-NEXT: @timeout: follows no clock
// CHECK-NEXT: @on_edge: may follow a clock
// Transitive through a register and an always_comb copy.
// CHECK-NEXT: @copy: may follow a clock
// CHECK-NEXT: @on_copy: may follow a clock
// Only @timeout writes these signals (bit edge, 8b/200b logic, struct, array, f64).
// CHECK-NEXT: @on_reset: follows no clock
// CHECK-NEXT: @on_quiet_types: follows no clock
// One clocked signal in a wait list is enough.
// CHECK-NEXT: @on_mixed: may follow a clock
// Initial outside a loop passes a clock wait once; in a loop it repeats.
// CHECK-NEXT: @once: follows no clock
// CHECK-NEXT: @repeats: may follow a clock
// A recurring timer could run as often as a clock.
// CHECK-NEXT: @timer: follows no clock
// CHECK-NEXT: @on_timer: may follow a clock
// Named events are opaque.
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
!drv = !simulation.driver<i1>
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
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 initial hierarchy "t"
    simulation.code_unit.decl 4 in 0 always hierarchy "e"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "c"
    simulation.code_unit.decl 6 in 0 always hierarchy "oc"
    simulation.code_unit.decl 7 in 0 always hierarchy "or"
    simulation.code_unit.decl 8 in 0 always hierarchy "qt"
    simulation.code_unit.decl 9 in 0 always hierarchy "om"
    simulation.code_unit.decl 10 in 0 initial hierarchy "o1"
    simulation.code_unit.decl 11 in 0 initial hierarchy "rp"
    simulation.code_unit.decl 12 in 0 always hierarchy "tm"
    simulation.code_unit.decl 13 in 0 always hierarchy "ot"
    simulation.code_unit.decl 14 in 0 always hierarchy "oe"
    simulation.code_unit.decl 15 in 0 continuous hierarchy "d"
    simulation.code_unit.decl 16 in 0 continuous hierarchy "dq"
    simulation.code_unit.decl 17 in 0 always hierarchy "on"
    simulation.code_unit.decl 18 in 0 always hierarchy "oq"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %0 = simulation.spawn @clock(%c) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @timeout(%c) : !simulation.context -> !simulation.process
      %2 = simulation.spawn @on_edge(%c) : !simulation.context -> !simulation.process
      %3 = simulation.spawn @copy(%c) : !simulation.context -> !simulation.process
      %4 = simulation.spawn @on_copy(%c) : !simulation.context -> !simulation.process
      %5 = simulation.spawn @on_reset(%c) : !simulation.context -> !simulation.process
      %6 = simulation.spawn @on_quiet_types(%c) : !simulation.context -> !simulation.process
      %7 = simulation.spawn @on_mixed(%c) : !simulation.context -> !simulation.process
      %8 = simulation.spawn @once(%c) : !simulation.context -> !simulation.process
      %9 = simulation.spawn @repeats(%c) : !simulation.context -> !simulation.process
      %10 = simulation.spawn @timer(%c) : !simulation.context -> !simulation.process
      %11 = simulation.spawn @on_timer(%c) : !simulation.context -> !simulation.process
      %12 = simulation.spawn @on_event(%c) : !simulation.context -> !simulation.process
      %13 = simulation.spawn @drive(%c) : !simulation.context -> !simulation.process
      %14 = simulation.spawn @drive_quiet(%c) : !simulation.context -> !simulation.process
      %15 = simulation.spawn @on_net(%c) : !simulation.context -> !simulation.process
      %16 = simulation.spawn @on_quiet_net(%c) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %k = simulation.context.storage %c[0] : !bit
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !bit -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !bit
      cf.br ^w
    }
    simulation.func private @timeout(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %rst = simulation.context.storage %c[3] : !bit
      %w = simulation.context.storage %c[4] : !word
      %wd = simulation.context.storage %c[5] : !wide
      %p = simulation.context.storage %c[8] : !simulation.ref<!pair>
      %a = simulation.context.storage %c[9] : !simulation.ref<!array>
      %f = simulation.context.storage %c[10] : !simulation.ref<f64>
      %now = simulation.time.now %c
      %d = simulation.time.scale %now by 1 signed = false : i64
      simulation.suspend.delay %d to ^e
    ^e:
      %t = arith.constant true
      simulation.ref.store %t to %rst : i1, !bit
      %vw = simulation.ref.load %w : !word -> !simulation.logic<8>
      simulation.ref.store %vw to %w : !simulation.logic<8>, !word
      %vwd = simulation.ref.load %wd : !wide -> !simulation.packed_array<199 : 0 x !simulation.logic<1>>
      simulation.ref.store %vwd to %wd : !simulation.packed_array<199 : 0 x !simulation.logic<1>>, !wide
      %vp = simulation.ref.load %p : !simulation.ref<!pair> -> !pair
      simulation.ref.store %vp to %p : !pair, !simulation.ref<!pair>
      %va = simulation.ref.load %a : !simulation.ref<!array> -> !array
      simulation.ref.store %va to %a : !array, !simulation.ref<!array>
      %vf = simulation.ref.load %f : !simulation.ref<f64> -> f64
      simulation.ref.store %vf to %f : f64, !simulation.ref<f64>
      simulation.return
    }
    simulation.func private @on_edge(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %k = simulation.context.storage %c[0] : !bit
      %q = simulation.context.storage %c[1] : !bit
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b : !bit
    ^b:
      %v = simulation.ref.load %q : !bit -> i1
      simulation.nba.enqueue %v to %q : (i1, !bit) -> ()
      cf.br ^w
    }
    simulation.func private @copy(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %q = simulation.context.storage %c[1] : !bit
      %o = simulation.context.storage %c[2] : !bit
      cf.br ^b
    ^b:
      %v = simulation.ref.load %q : !bit -> i1
      simulation.ref.store %v to %o : i1, !bit
      simulation.suspend.change %q to ^b : !bit
    }
    simulation.func private @on_copy(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %o = simulation.context.storage %c[2] : !bit
      cf.br ^w
    ^w:
      simulation.suspend.change %o to ^w : !bit
    }
    simulation.func private @on_reset(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      %rst = simulation.context.storage %c[3] : !bit
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %rst to ^w : !bit
    }
    simulation.func private @on_quiet_types(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      %rst = simulation.context.storage %c[3] : !bit
      %w = simulation.context.storage %c[4] : !word
      %wd = simulation.context.storage %c[5] : !wide
      %p = simulation.context.storage %c[8] : !simulation.ref<!pair>
      %a = simulation.context.storage %c[9] : !simulation.ref<!array>
      %f = simulation.context.storage %c[10] : !simulation.ref<f64>
      cf.br ^w
    ^w:
      simulation.suspend.any %rst, %w, %wd, %p, %a, %f edges [0, 0, 0, 0, 0, 0] to ^w : !bit, !word, !wide, !simulation.ref<!pair>, !simulation.ref<!array>, !simulation.ref<f64>
    }
    simulation.func private @on_mixed(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 9 : i64}> {
      %rst = simulation.context.storage %c[3] : !bit
      %o = simulation.context.storage %c[2] : !bit
      cf.br ^w
    ^w:
      simulation.suspend.any %rst, %o edges [0, 0] to ^w : !bit, !bit
    }
    simulation.func private @once(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 10 : i64}> {
      %k = simulation.context.storage %c[0] : !bit
      simulation.suspend.edge posedge %k to ^e : !bit
    ^e:
      simulation.return
    }
    simulation.func private @repeats(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 11 : i64}> {
      %k = simulation.context.storage %c[0] : !bit
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^w : !bit
    }
    simulation.func private @timer(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      %tk = simulation.context.storage %c[6] : !bit
      cf.br ^w
    ^w:
      %now = simulation.time.now %c
      %d = simulation.time.scale %now by 1 signed = false : i64
      simulation.suspend.delay %d to ^b
    ^b:
      %v = simulation.ref.load %tk : !bit -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %tk : i1, !bit
      cf.br ^w
    }
    simulation.func private @on_timer(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 13 : i64}> {
      %tk = simulation.context.storage %c[6] : !bit
      cf.br ^w
    ^w:
      simulation.suspend.change %tk to ^w : !bit
    }
    simulation.func private @on_event(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 14 : i64}> {
      %ev = simulation.context.storage %c[7] : !simulation.ref<!simulation.event>
      cf.br ^w
    ^w:
      %v = simulation.ref.load %ev : !simulation.ref<!simulation.event> -> !simulation.event
      simulation.suspend.event %v to ^w
    }
    simulation.func private @drive(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 15 : i64}> {
      %in = simulation.context.storage %c[1] : !bit
      %out = simulation.context.driver %c[0] : !drv
      cf.br ^b
    ^b:
      %v = simulation.ref.load %in : !bit -> i1
      simulation.driver.drive %out = %v : !drv, i1
      simulation.suspend.change %in to ^b : !bit
    }
    simulation.func private @drive_quiet(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 16 : i64}> {
      %in = simulation.context.storage %c[3] : !bit
      %out = simulation.context.driver %c[1] : !drv
      cf.br ^b
    ^b:
      %v = simulation.ref.load %in : !bit -> i1
      simulation.driver.drive %out = %v : !drv, i1
      simulation.suspend.change %in to ^b : !bit
    }
    simulation.func private @on_net(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 17 : i64}> {
      %n = simulation.context.net %c[0] : !net
      cf.br ^w
    ^w:
      simulation.suspend.change %n to ^w : !net
    }
    simulation.func private @on_quiet_net(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 18 : i64}> {
      %n = simulation.context.net %c[1] : !net
      cf.br ^w
    ^w:
      simulation.suspend.change %n to ^w : !net
    }
  }
}
