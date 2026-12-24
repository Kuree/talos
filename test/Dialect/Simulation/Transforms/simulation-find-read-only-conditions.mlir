// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-find-read-only-conditions))' | FileCheck %s

// IEEE 1800-2023 9.4.3: the process of a wait statement tests its condition
// when it runs, and so may test it more often than the condition changes. Only
// a condition that writes nothing, itself or through a function it calls, may
// be evaluated like that. The message of an error that ends the simulation does
// not count. A callee without a body may write. The observer of an event control
// is evaluated for each change (9.4.2) and gets no mark.

simulation.design @d {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design hierarchy "d.v" debug "v"
  simulation.storage.decl 1 in 0 : i32 design hierarchy "d.calls" debug "calls"
  simulation.code_unit.decl 1 in 0 function hierarchy "d.double"
  simulation.code_unit.decl 2 in 0 function hierarchy "d.count"
  simulation.code_unit.decl 3 in 0 function hierarchy "d.unknown"
  simulation.code_unit.decl 4 in 0 observer hierarchy "d.reads"
  simulation.code_unit.decl 5 in 0 observer hierarchy "d.increments"
  simulation.code_unit.decl 6 in 0 observer hierarchy "d.counts"
  simulation.code_unit.decl 7 in 0 observer hierarchy "d.calls_unknown"
  simulation.code_unit.decl 8 in 0 observer hierarchy "d.event"
  simulation.code_unit.decl 9 in 0 initial hierarchy "d.waits"

  // Its local variable ends with the call.
  simulation.func private @double(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i32 {simulation.capture_kind = 1 : i32}) -> i32
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %local = simulation.ref.alloc %value : i32 -> !simulation.ref<i32>
    %twice = arith.addi %value, %value : i32
    simulation.ref.store %twice to %local : i32, !simulation.ref<i32>
    %result = simulation.ref.load %local : !simulation.ref<i32> -> i32
    simulation.return %result : i32
  }
  simulation.func private @count(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %calls: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
      <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
    %one = arith.constant 1 : i32
    %old = simulation.ref.load %calls : !simulation.ref<i32> -> i32
    %new = arith.addi %old, %one : i32
    simulation.ref.store %new to %calls : i32, !simulation.ref<i32>
    simulation.return
  }
  simulation.func private @unknown(!simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}>

  // CHECK: simulation.func private @reads(
  // CHECK-SAME: simulation.observer_reads_only
  simulation.func private @reads(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      -> i1 <{code_unit_id = 4 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    %value = simulation.ref.load %v : !simulation.ref<i32> -> i32
    %twice = simulation.call @double(%ctx, %value) : (!simulation.context, i32) -> i32
    %limit = arith.constant 3 : i32
    %result = arith.cmpi sgt, %twice, %limit : i32
    %zero = arith.constant 0 : i32
    %null = arith.cmpi eq, %value, %zero : i32
    cf.cond_br %null, ^null, ^valid
  ^null:
    %text = simulation.bytes.constant "null handle"
    simulation.display %ctx to %limit(%text) newline = true radix = <decimal> flags = [0] : !simulation.bytes
    simulation.fatal %ctx, %zero
    simulation.return %null : i1
  ^valid:
    simulation.return %result : i1
  }

  // CHECK: simulation.func private @increments(
  // CHECK-NOT: simulation.observer_reads_only
  simulation.func private @increments(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      -> i1 <{code_unit_id = 5 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    %one = arith.constant 1 : i32
    %value = simulation.ref.load %v : !simulation.ref<i32> -> i32
    %new = arith.addi %value, %one : i32
    simulation.ref.store %new to %v : i32, !simulation.ref<i32>
    %true = arith.constant true
    simulation.return %true : i1
  }
  simulation.func private @counts(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %calls: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
      -> i1 <{code_unit_id = 6 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    simulation.call @count(%ctx, %calls) : (!simulation.context, !simulation.ref<i32>) -> ()
    %true = arith.constant true
    simulation.return %true : i1
  }
  simulation.func private @calls_unknown(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      -> i1 <{code_unit_id = 7 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    simulation.call @unknown(%ctx) : (!simulation.context) -> ()
    %true = arith.constant true
    simulation.return %true : i1
  }
  simulation.func private @event(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      -> i1 <{code_unit_id = 8 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
    %value = simulation.ref.load %v : !simulation.ref<i32> -> i32
    %bit = arith.trunci %value : i32 to i1
    simulation.return %bit : i1
  }

  simulation.func private @waits(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %v: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
      %calls: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
      <{code_unit_id = 9 : i64, domain = 0 : i32, entry_kind = 1 : i32, home_region = 2 : i32}> {
    %false = arith.constant false
    %reads = simulation.observer.bind @reads values(%v : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %reads, %false conditions 0 edges [0] indices [-1] to ^one {schedule.condition_wait} : !simulation.observer<i1>, i1
  ^one:
    %increments = simulation.observer.bind @increments values(%v : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %increments, %false conditions 0 edges [0] indices [-1] to ^two {schedule.condition_wait} : !simulation.observer<i1>, i1
  ^two:
    %counts = simulation.observer.bind @counts values(%calls : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %counts, %false conditions 0 edges [0] indices [-1] to ^three {schedule.condition_wait} : !simulation.observer<i1>, i1
  ^three:
    %unknown = simulation.observer.bind @calls_unknown values(%v : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %unknown, %false conditions 0 edges [0] indices [-1] to ^four {schedule.condition_wait} : !simulation.observer<i1>, i1
  ^four:
    %event = simulation.observer.bind @event values(%v : !simulation.ref<i32>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %event, %false conditions 0 edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
  ^done:
    simulation.return
  }
}
