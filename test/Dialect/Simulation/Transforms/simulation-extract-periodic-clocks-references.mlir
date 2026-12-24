// RUN: talos-opt %s --split-input-file --allow-unregistered-dialect --talos-sim-extract-periodic-clocks | FileCheck %s

// A clock that writes 1 and 0 alternately is rewritten to invert its value only
// if nothing else writes it. A write through a reference counts for each
// variable that the reference may denote (IEEE 1800-2023 13.5.2). Here a task
// writes the clock through its formal.
// CHECK-LABEL: simulation.design @task_call
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @task_call {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 task hierarchy "set"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      simulation.task.call @set(%ctx, %clock) arguments 2 to ^done : !simulation.context, !simulation.ref<i1>
    ^done:
      simulation.return
    }
    simulation.func private @set(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant true
      simulation.ref.store %one to %x : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}

// -----

// The callee of a task call in its native form can write as well.
// CHECK-LABEL: simulation.design @native_task_call
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @native_task_call {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 task hierarchy "set"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      schedule.task.call @set(%ctx, %clock) arguments 2 to ^done : !simulation.context, !simulation.ref<i1>
    ^done:
      simulation.return
    }
    simulation.func private @set(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant true
      simulation.ref.store %one to %x : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}

// -----

// A function gets the reference in the form that is independent of its origin.
// CHECK-LABEL: simulation.design @function_call
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @function_call {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 function hierarchy "set"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      %x = simulation.argument_ref.from_ref %clock : !simulation.ref<i1> -> !simulation.argument_ref<i1>
      simulation.call @set(%ctx, %x) : (!simulation.context, !simulation.argument_ref<i1>) -> ()
      simulation.return
    }
    simulation.func private @set(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.argument_ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant true
      simulation.argument_ref.store %one to %x : i1, !simulation.argument_ref<i1>
      simulation.return
    }
  }
}

// -----

// The formal is passed on before it is written.
// CHECK-LABEL: simulation.design @nested_call
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @nested_call {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 function hierarchy "set"
    simulation.code_unit.decl 5 in 0 function hierarchy "inner"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      %x = simulation.argument_ref.from_ref %clock : !simulation.ref<i1> -> !simulation.argument_ref<i1>
      simulation.call @set(%ctx, %x) : (!simulation.context, !simulation.argument_ref<i1>) -> ()
      simulation.return
    }
    simulation.func private @set(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.argument_ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      simulation.call @inner(%ctx, %x) : (!simulation.context, !simulation.argument_ref<i1>) -> ()
      simulation.return
    }
    simulation.func private @inner(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.argument_ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %one = arith.constant true
      simulation.argument_ref.store %one to %x : i1, !simulation.argument_ref<i1>
      simulation.return
    }
  }
}

// -----

// A process that the other one starts captures the reference. A clocking block
// output is driven like this too, with a nonblocking update.
// CHECK-LABEL: simulation.design @spawned_process
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @spawned_process {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 fork hierarchy "drive"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      %d = simulation.spawn @drive(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @drive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant true
      simulation.nba.enqueue %one to %x : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}

// -----

// The target is selected at run time, as through a virtual interface.
// CHECK-LABEL: simulation.design @selected_reference
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @selected_reference {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      %sel = arith.constant true
      %ref1 = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      cf.cond_br %sel, ^set(%clock : !simulation.ref<i1>), ^set(%ref1 : !simulation.ref<i1>)
    ^set(%x: !simulation.ref<i1>):
      %one = arith.constant true
      simulation.ref.store %one to %x : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}

// -----

// Any method may write what a virtual call passes by reference.
// CHECK-LABEL: simulation.design @virtual_method
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @virtual_method {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 function hierarchy "set"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.class.decl @Setter id 1 <{is_abstract = false, is_final = true, is_interface = false}>
    simulation.class.method @Setter_set of @Setter slot 0 signature_id 17 implemented_by @set :
      (!simulation.context, !simulation.class_handle<@Setter>, !simulation.argument_ref<i1>) -> ()
      <{is_final = true, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      %x = simulation.argument_ref.from_ref %clock : !simulation.ref<i1> -> !simulation.argument_ref<i1>
      %object = simulation.class.null : !simulation.class_handle<@Setter>
      simulation.class.virtual_call %object[@Setter_set] slot 0 signature_id 17 (%x) : (!simulation.class_handle<@Setter>, !simulation.argument_ref<i1>) -> ()
      simulation.return
    }
    simulation.func private @set(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@Setter> {simulation.capture_kind = 1 : i32},
        %x: !simulation.argument_ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant true
      simulation.argument_ref.store %one to %x : i1, !simulation.argument_ref<i1>
      simulation.return
    }
  }
}

// -----

// Nothing is known about the target of this write: it may be the clock.
// CHECK-LABEL: simulation.design @unknown_target
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @unknown_target {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      %x = "test.reference"() : () -> !simulation.ref<i1>
      %one = arith.constant true
      simulation.ref.store %one to %x : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}

// -----

// An operation that says nothing about its effects may write the clock.
// CHECK-LABEL: simulation.design @unknown_operation
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
// CHECK: simulation.suspend.edge
// CHECK-NOT: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @unknown_operation {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      "test.use"(%clock) : (!simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}

// -----

// A task that only reads the clock, and a write that selects one of two other
// variables at run time, leave the clock to its process.
// CHECK-LABEL: simulation.design @read_only
// CHECK: simulation.func private @clock
// CHECK: simulation.ref.load
// CHECK: arith.xori
// CHECK: simulation.func private @other
module {
  simulation.design @read_only {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.code_unit.decl 4 in 0 task hierarchy "get"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 13
      simulation.suspend.delay %t to ^go
    ^go:
      simulation.task.call @get(%ctx, %clock) arguments 2 to ^done : !simulation.context, !simulation.ref<i1>
    ^done:
      %ref2 = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %sel = arith.constant true
      %ref1 = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      cf.cond_br %sel, ^set(%ref2 : !simulation.ref<i1>), ^set(%ref1 : !simulation.ref<i1>)
    ^set(%x: !simulation.ref<i1>):
      %one = arith.constant true
      simulation.ref.store %one to %x : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func private @get(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: !simulation.ref<i1> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %v = simulation.ref.load %x : !simulation.ref<i1> -> i1
      simulation.return
    }
  }
}
