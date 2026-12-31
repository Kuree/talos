// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-mark-state-only-waits))' | FileCheck %s

// A run from a marked wait changes only variables and nets that hold bits, and
// does the same each time that it begins with the same state. What it reads
// does not matter.
!ref = !simulation.ref<i8>
!box = !simulation.class_handle<@Box>
!field = !simulation.managed_ref<i8, @Box>
!text = !simulation.string

module {
  simulation.design @marks {
    simulation.scope.decl 0
    simulation.class.decl @Box id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @Box_value of @Box at 0 : i8 <{is_static = false, is_weak = false}>
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : !box design
    simulation.storage.decl 3 in 0 : !text design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.reads_object"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.writes_object"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.nonblocking"
    simulation.code_unit.decl 4 in 0 always hierarchy "top.star"
    simulation.code_unit.decl 5 in 0 always hierarchy "top.star_nonblocking"
    simulation.code_unit.decl 6 in 0 always hierarchy "top.explicit"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "top.random"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "top.calls_random"
    simulation.code_unit.decl 9 in 0 function hierarchy "top.draw"
    simulation.code_unit.decl 10 in 0 always_comb hierarchy "top.calls_task"
    simulation.code_unit.decl 11 in 0 task hierarchy "top.store"
    simulation.code_unit.decl 12 in 0 always_comb hierarchy "top.counts"
    simulation.code_unit.decl 13 in 0 always_comb hierarchy "top.keeps_storage"
    simulation.code_unit.decl 14 in 0 always_comb hierarchy "top.writes_string"
    simulation.code_unit.decl 15 in 0 initial hierarchy "top.once"
    simulation.code_unit.decl 16 in 0 initial hierarchy "top.repeats"
    simulation.code_unit.decl 17 in 0 always_comb hierarchy "top.filters"
    simulation.code_unit.decl 18 in 0 always_comb hierarchy "top.keeps_address"

    // CHECK-LABEL: simulation.func private @reads_object(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.state_only_wait} :
    simulation.func private @reads_object(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %handle = simulation.context.storage %ctx[2] : !simulation.ref<!box>
      cf.br ^body
    ^body:
      %object = simulation.ref.load %handle : !simulation.ref<!box> -> !box
      %field = simulation.class.field_ref %object[@Box_value] : !box -> !field
      %value = simulation.managed.load %field : !field -> i8
      simulation.ref.store %value to %x : i8, !ref
      simulation.suspend.change %y to ^body : !ref
    }
    // CHECK-LABEL: simulation.func private @writes_object(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @writes_object(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %y = simulation.context.storage %ctx[1] : !ref
      %handle = simulation.context.storage %ctx[2] : !simulation.ref<!box>
      cf.br ^body
    ^body:
      %object = simulation.ref.load %handle : !simulation.ref<!box> -> !box
      %field = simulation.class.field_ref %object[@Box_value] : !box -> !field
      %value = simulation.ref.load %y : !ref -> i8
      simulation.managed.store %value to %field : i8, !field
      simulation.suspend.change %y to ^body : !ref
    }
    // Nothing else assigns to a variable of always_comb (IEEE 1800-2023
    // 9.2.2.2), but other blocks may assign to that of an always procedure.
    // CHECK-LABEL: simulation.func private @nonblocking(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.state_only_wait} :
    simulation.func private @nonblocking(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %y : !ref -> i8
      simulation.nba.enqueue %value to %x : (i8, !ref) -> ()
      simulation.suspend.change %y to ^body : !ref
    }
    // CHECK-LABEL: simulation.func private @star(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.state_only_wait, schedule.top_level_wildcard_wait} :
    simulation.func private @star(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %y : !ref -> i8
      simulation.ref.store %value to %x : i8, !ref
      simulation.suspend.change %y to ^body {schedule.top_level_wildcard_wait} : !ref
    }
    // CHECK-LABEL: simulation.func private @star_nonblocking(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.top_level_wildcard_wait} :
    simulation.func private @star_nonblocking(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %y : !ref -> i8
      simulation.nba.enqueue %value to %x : (i8, !ref) -> ()
      simulation.suspend.change %y to ^body {schedule.top_level_wildcard_wait} : !ref
    }
    // always @(y) x = y;
    // CHECK-LABEL: simulation.func private @explicit(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @explicit(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %y : !ref -> i8
      simulation.ref.store %value to %x : i8, !ref
      simulation.suspend.change %y to ^body : !ref
    }
    // CHECK-LABEL: simulation.func private @random(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @random(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %value = simulation.random.next %ctx : (!simulation.context) -> i64
      simulation.suspend.change %y to ^body : !ref
    }
    // CHECK-LABEL: simulation.func private @calls_random(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @calls_random(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      simulation.call @draw(%ctx) : (!simulation.context) -> ()
      simulation.suspend.change %y to ^body : !ref
    }
    simulation.func private @draw(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 9 : i64}> {
      %value = simulation.random.next %ctx : (!simulation.context) -> i64
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @calls_task(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.state_only_wait} :
    simulation.func private @calls_task(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 10 : i64}> {
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %false = arith.constant false
      simulation.process.own_updates %false
      simulation.task.call @store(%ctx) arguments 1 to ^wait : !simulation.context
    ^wait:
      simulation.suspend.change %y to ^body : !ref
    }
    simulation.func private @store(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 11 : i64}> {
      %one = arith.constant 1 : i8
      %x = simulation.context.storage %ctx[0] : !ref
      simulation.ref.store %one to %x : i8, !ref
      simulation.return
    }
    // A value that the process carries over its wait.
    // CHECK-LABEL: simulation.func private @counts(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1(%{{.*}} : i8) : !simulation.ref<i8>
    simulation.func private @counts(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 12 : i64}> {
      %one = arith.constant 1 : i8
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body(%one : i8)
    ^body(%count: i8):
      %next = arith.addi %count, %one : i8
      simulation.ref.store %next to %x : i8, !ref
      simulation.suspend.change %y to ^body(%next : i8) : !ref
    }
    // The countdown of an exchange filter decides nothing about the values.
    // CHECK-LABEL: simulation.func private @filters(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1(%{{.*}} : i32) {schedule.exchange_state, schedule.state_only_wait} :
    simulation.func private @filters(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 17 : i64}> {
      %one = arith.constant 1 : i32
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^body(%one : i32)
    ^body(%countdown: i32):
      %next = arith.subi %countdown, %one : i32
      simulation.suspend.change %y to ^body(%next : i32) {schedule.exchange_state} : !ref
    }
    // What each run calculates from the same values is the same.
    // CHECK-LABEL: simulation.func private @keeps_address(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb2 {schedule.state_only_wait} :
    simulation.func private @keeps_address(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 18 : i64}> {
      %one = arith.constant 1 : i8
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^wait
    ^wait:
      %x = simulation.context.storage %ctx[0] : !ref
      simulation.suspend.change %y to ^body : !ref
    ^body:
      simulation.ref.store %one to %x : i8, !ref
      cf.br ^wait
    }
    // Storage of the process itself, which nothing compares.
    // CHECK-LABEL: simulation.func private @keeps_storage(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @keeps_storage(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 13 : i64}> {
      %y = simulation.context.storage %ctx[1] : !ref
      %zero = arith.constant 0 : i8
      %own = simulation.ref.alloc %zero : i8 -> !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %y : !ref -> i8
      simulation.ref.store %value to %own : i8, !ref
      simulation.suspend.change %y to ^body : !ref
    }
    // CHECK-LABEL: simulation.func private @writes_string(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @writes_string(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 14 : i64}> {
      %y = simulation.context.storage %ctx[1] : !ref
      %string = simulation.context.storage %ctx[3] : !simulation.ref<!text>
      cf.br ^body
    ^body:
      %text = simulation.string.literal "a"
      simulation.ref.store %text to %string : !text, !simulation.ref<!text>
      simulation.suspend.change %y to ^body : !ref
    }
    // initial begin @(y) x = 1; end
    // CHECK-LABEL: simulation.func private @once(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.state_only_wait} :
    simulation.func private @once(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 15 : i64}> {
      %one = arith.constant 1 : i8
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      simulation.suspend.change %y to ^body : !ref
    ^body:
      simulation.ref.store %one to %x : i8, !ref
      simulation.return
    }
    // initial forever @(y) x = 1;
    // CHECK-LABEL: simulation.func private @repeats(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb2 : !simulation.ref<i8>
    simulation.func private @repeats(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 16 : i64}> {
      %one = arith.constant 1 : i8
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.change %y to ^body : !ref
    ^body:
      simulation.ref.store %one to %x : i8, !ref
      cf.br ^wait
    }
  }
}
