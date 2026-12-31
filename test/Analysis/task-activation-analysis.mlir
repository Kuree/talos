// RUN: talos-opt %s --test-talos-task-activation -o /dev/null 2>&1 | FileCheck %s

// What running each subroutine may do to the activation that called it.
// A task enable passes on whether the task suspends, keeps its activation,
// latches termination (IEEE 1800-2023 13.3) or controls a process; an
// ordinary call, a dynamic dispatch to any class method body (8.20) and a
// checked status that may report a killed caller pass on only whether the
// callee may kill its caller or control a process (9.6, 9.7, 24.7). A
// recursive enable suspends. Disabling a block the subroutine entered itself
// controls no other process.

// CHECK-LABEL: @actor: enables-task keeps-activation latches-termination kills-caller controls-processes{{$}}
// CHECK-NEXT: @outer: enables-task latches-termination nonsuspending{{$}}
// CHECK-NEXT: @inner: latches-termination nonsuspending leaf{{$}}
// CHECK-NEXT: @helper: latches-termination{{$}}
// CHECK-NEXT: @waits: suspends{{$}}
// CHECK-NEXT: @calls_waits: suspends enables-task{{$}}
// CHECK-NEXT: @unscoped: keeps-activation nonsuspending leaf{{$}}
// CHECK-NEXT: @calls_unscoped: enables-task keeps-activation nonsuspending{{$}}
// CHECK-NEXT: @ping: suspends enables-task{{$}}
// CHECK-NEXT: @pong: suspends enables-task{{$}}
// CHECK-NEXT: @self: suspends enables-task{{$}}
// CHECK-NEXT: @calls_ping: suspends enables-task{{$}}
// CHECK-NEXT: @die: suspends kills-caller controls-processes{{$}}
// CHECK-NEXT: @wrap: kills-caller controls-processes{{$}}
// CHECK-NEXT: @pauser: suspends controls-processes{{$}}
// CHECK-NEXT: @method: keeps-activation nonsuspending leaf{{$}}
// CHECK-NEXT: @unresolved: suspends enables-task follows-time{{$}}
// CHECK-NEXT: @dispatcher: kills-caller controls-processes{{$}}
// CHECK-NEXT: @vkill: suspends keeps-activation kills-caller controls-processes{{$}}
// CHECK-NEXT: @direct: kills-caller controls-processes{{$}}
// CHECK-NEXT: @checked: kills-caller controls-processes{{$}}
// CHECK-NEXT: @stops_children: controls-processes nonsuspending leaf{{$}}
// CHECK-NEXT: @calls_stops: enables-task controls-processes nonsuspending{{$}}
// CHECK-NEXT: @disables_named: suspends controls-processes{{$}}
// CHECK-NEXT: @calls_disables: controls-processes{{$}}
// CHECK-NEXT: @exits_own: suspends{{$}}
// IEEE 1800-2023 24.7: $exit kills every thread of its program, the one that
// calls it included, so its caller is killed too.
// CHECK-NEXT: @exits_program: keeps-activation kills-caller controls-processes{{$}}
// CHECK-NEXT: @calls_exit: kills-caller controls-processes{{$}}
// IEEE 1800-2023 9.6.2: a function that exits a block enclosing the call of
// it, itself or through a function it calls, leaves it through the frame of
// the task that made the call, which so keeps its activation.
// CHECK-NEXT: @exits_block: suspends keeps-activation controls-processes exits-caller{{$}}
// CHECK-NEXT: @calls_exits_block: keeps-activation controls-processes exits-caller{{$}}
// CHECK-NEXT: @task_calls_exits: keeps-activation controls-processes exits-caller nonsuspending leaf{{$}}
// CHECK-NEXT: @enables_exits: enables-task keeps-activation controls-processes nonsuspending{{$}}
// IEEE 1800-2023 21.2.3: the result of a function that uses the time can differ
// although nothing it reads was written. Printing the time changes no result.
// CHECK-NEXT: @now: follows-time{{$}}
// CHECK-NEXT: @calls_now: follows-time{{$}}
// CHECK-NEXT: @prints_time: keeps-activation{{$}}

// A dynamic dispatch that may run a method without a body may do anything.
// CHECK-NEXT: @opaque_dispatcher: kills-caller controls-processes follows-time{{$}}
module {
  simulation.design @task_activation {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "actor"
    simulation.code_unit.decl 2 in 0 task hierarchy "outer"
    simulation.code_unit.decl 3 in 0 task hierarchy "inner"
    simulation.code_unit.decl 4 in 0 function hierarchy "helper"
    simulation.code_unit.decl 5 in 0 task hierarchy "waits"
    simulation.code_unit.decl 6 in 0 task hierarchy "calls_waits"
    simulation.code_unit.decl 7 in 0 task hierarchy "unscoped"
    simulation.code_unit.decl 8 in 0 task hierarchy "calls_unscoped"
    simulation.code_unit.decl 9 in 0 task hierarchy "ping"
    simulation.code_unit.decl 10 in 0 task hierarchy "pong"
    simulation.code_unit.decl 11 in 0 task hierarchy "self"
    simulation.code_unit.decl 12 in 0 task hierarchy "calls_ping"
    simulation.code_unit.decl 13 in 0 function hierarchy "die"
    simulation.code_unit.decl 14 in 0 function hierarchy "wrap"
    simulation.code_unit.decl 15 in 0 function hierarchy "pauser"
    simulation.code_unit.decl 16 in 0 task hierarchy "method"
    simulation.code_unit.decl 17 in 0 task hierarchy "unresolved"
    simulation.code_unit.decl 18 in 0 function hierarchy "vkill"
    simulation.code_unit.decl 19 in 0 function hierarchy "dispatcher"
    simulation.code_unit.decl 20 in 0 function hierarchy "checked"
    simulation.code_unit.decl 21 in 0 function hierarchy "direct"
    simulation.code_unit.decl 22 in 0 task hierarchy "stops_children"
    simulation.code_unit.decl 23 in 0 task hierarchy "calls_stops"
    simulation.code_unit.decl 24 in 0 function hierarchy "disables_named"
    simulation.code_unit.decl 25 in 0 function hierarchy "calls_disables"
    simulation.code_unit.decl 26 in 0 function hierarchy "exits_own"
    simulation.code_unit.decl 27 in 0 function hierarchy "exits_program"
    simulation.code_unit.decl 28 in 0 function hierarchy "calls_exit"
    simulation.code_unit.decl 29 in 0 function hierarchy "exits_block"
    simulation.code_unit.decl 30 in 0 function hierarchy "calls_exits_block"
    simulation.code_unit.decl 31 in 0 task hierarchy "task_calls_exits"
    simulation.code_unit.decl 33 in 0 function hierarchy "now"
    simulation.code_unit.decl 34 in 0 function hierarchy "calls_now"
    simulation.code_unit.decl 35 in 0 function hierarchy "prints_time"
    simulation.code_unit.decl 32 in 0 task hierarchy "enables_exits"
    simulation.class.decl @cls id 1 <{
      is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @cls_run of @cls implemented_by @method :
        (!simulation.context) -> () <{
      is_final = false, is_pure = false, is_static = true,
      is_task = true, is_virtual = false, debug_name = "run"
    }>
    simulation.class.method @cls_die of @cls slot 0 signature_id 1 implemented_by @vkill :
        (!simulation.context, !simulation.class_handle<@cls>, !simulation.process) -> () <{
      is_final = false, is_pure = false, is_static = false,
      is_task = false, is_virtual = true, debug_name = "die"
    }>

    simulation.func @actor(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %current = simulation.process.current
      simulation.call @wrap(%ctx, %current) : (!simulation.context, !simulation.process) -> ()
      simulation.task.call @outer(%ctx) arguments 1 to ^next : !simulation.context
    ^next:
      simulation.task.call @calls_unscoped(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @outer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      simulation.task.call @inner(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @inner(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      simulation.call @helper(%ctx) : (!simulation.context) -> ()
      %ended = simulation.termination.requested %ctx
      cf.cond_br %ended, ^end, ^end
    ^end:
      simulation.return
    }

    simulation.func private @helper(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %verbosity = arith.constant 1 : i32
      simulation.finish %ctx, %verbosity
      simulation.return
    }

    simulation.func private @waits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 5 : i64}> {
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      simulation.return
    }

    simulation.func private @calls_waits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 6 : i64}> {
      simulation.task.call @waits(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @unscoped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 7 : i64}> {
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "%m"
      simulation.display %ctx to %stdout(%format) newline = true radix = <decimal> flags = [0] : !simulation.bytes
      simulation.return
    }

    simulation.func private @calls_unscoped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 8 : i64}> {
      simulation.task.call @unscoped(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @ping(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 9 : i64}> {
      simulation.task.call @pong(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @pong(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 10 : i64}> {
      simulation.task.call @ping(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @self(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 11 : i64}> {
      simulation.task.call @self(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @calls_ping(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 12 : i64}> {
      simulation.task.call @ping(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 13 : i64}> {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @wrap(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 14 : i64}> {
      simulation.call @die(%ctx, %target) : (!simulation.context, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @pauser(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 15 : i64}> {
      simulation.process.control suspend %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @method(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 16 : i64}> {
      simulation.return
    }

    simulation.func private @unresolved(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 17 : i64}> {
      simulation.task.call @external(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @dispatcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@cls> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 19 : i64}> {
      simulation.class.virtual_call %this[@cls_die] slot 0 signature_id 1 (%target) : (!simulation.class_handle<@cls>, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @vkill(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@cls> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 18 : i64}> {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @direct(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@cls> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 21 : i64}> {
      simulation.class.direct_call @vkill %this(%target) : (!simulation.class_handle<@cls>, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @checked(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %bits: i32 {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 20 : i64}> {
      %status = runtime.status.from_bits %bits
      simulation.status.check %status caller_kill
      simulation.return
    }

    simulation.func private @stops_children(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 22 : i64}> {
      simulation.children.disable
      simulation.return
    }

    simulation.func private @calls_stops(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 23 : i64}> {
      simulation.task.call @stops_children(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @disables_named(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 24 : i64}> {
      simulation.control.disable 7 <{hierarchical = true}>
      simulation.return
    }

    simulation.func private @calls_disables(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 25 : i64}> {
      simulation.call @disables_named(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    simulation.func private @exits_own(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 26 : i64}> {
      %block = simulation.control.enter 8
      simulation.control.disable 8 activation %block
      simulation.return
    }

    simulation.func private @exits_program(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 27 : i64}> {
      simulation.program.exit %ctx
      simulation.return
    }

    simulation.func private @calls_exit(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 28 : i64}> {
      simulation.call @exits_program(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    simulation.func private @exits_block(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 29 : i64}> {
      simulation.control.disable 7 <{hierarchical = true}>
      %escape = simulation.control.escape_pending
      cf.cond_br %escape, ^abandon, ^continue
    ^abandon:
      simulation.control.nonlocal_exit 7
      simulation.return
    ^continue:
      simulation.return
    }

    simulation.func private @calls_exits_block(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 30 : i64}> {
      simulation.call @exits_block(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    simulation.func private @task_calls_exits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 31 : i64}> {
      simulation.call @calls_exits_block(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    simulation.func private @enables_exits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 32 : i64}> {
      simulation.task.call @task_calls_exits(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @now(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64
        <{entry_kind = 8 : i32, code_unit_id = 33 : i64}> {
      %time = simulation.time.now %ctx
      simulation.return %time : i64
    }

    simulation.func private @calls_now(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64
        <{entry_kind = 8 : i32, code_unit_id = 34 : i64}> {
      %time = simulation.call @now(%ctx) : (!simulation.context) -> i64
      simulation.return %time : i64
    }

    simulation.func private @prints_time(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 35 : i64}> {
      %time = simulation.time.now %ctx
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%time) newline = true radix = <decimal> flags = [0] : i64
      simulation.return
    }

    simulation.func private @external(
        !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32}>
  }

  simulation.design @opaque_method {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "opaque_dispatcher"
    simulation.class.decl @box id 1 <{
      is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @box_run of @box slot 0 signature_id 1 implemented_by @opaque :
        (!simulation.context, !simulation.class_handle<@box>) -> () <{
      is_final = false, is_pure = false, is_static = false,
      is_task = false, is_virtual = true, debug_name = "run"
    }>

    simulation.func private @opaque_dispatcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@box> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      simulation.class.virtual_call %this[@box_run] slot 0 signature_id 1 () : (!simulation.class_handle<@box>) -> ()
      simulation.return
    }

    simulation.func private @opaque(
        !simulation.context {simulation.capture_kind = 0 : i32},
        !simulation.class_handle<@box> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32}>
  }
}
