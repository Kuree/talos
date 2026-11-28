// RUN: talos-opt %s --test-talos-task-activation -o /dev/null 2>&1 | FileCheck %s

// What running each subroutine may do to the activation that called it.
// A task enable passes on whether the task suspends, keeps its activation or
// latches termination (IEEE 1800-2023 13.3); an ordinary call, a dynamic
// dispatch to any class method body (8.20) and a checked status that may
// report a killed caller pass on only whether the callee may kill its caller
// (9.7). A recursive enable suspends.

// CHECK-LABEL: @actor: enables-task keeps-activation latches-termination kills-caller
// CHECK-NEXT: @outer: enables-task latches-termination nonsuspending{{$}}
// CHECK-NEXT: @inner: latches-termination nonsuspending leaf{{$}}
// CHECK-NEXT: @helper: keeps-activation{{$}}
// CHECK-NEXT: @waits: suspends{{$}}
// CHECK-NEXT: @calls_waits: suspends enables-task{{$}}
// CHECK-NEXT: @unscoped: keeps-activation nonsuspending leaf{{$}}
// CHECK-NEXT: @calls_unscoped: enables-task keeps-activation nonsuspending{{$}}
// CHECK-NEXT: @ping: suspends enables-task{{$}}
// CHECK-NEXT: @pong: suspends enables-task{{$}}
// CHECK-NEXT: @self: suspends enables-task{{$}}
// CHECK-NEXT: @calls_ping: suspends enables-task{{$}}
// CHECK-NEXT: @die: suspends kills-caller{{$}}
// CHECK-NEXT: @wrap: kills-caller{{$}}
// CHECK-NEXT: @pauser: suspends{{$}}
// CHECK-NEXT: @method: keeps-activation nonsuspending leaf{{$}}
// CHECK-NEXT: @unresolved: suspends enables-task{{$}}
// CHECK-NEXT: @dispatcher: kills-caller{{$}}
// CHECK-NEXT: @vkill: suspends keeps-activation kills-caller{{$}}
// CHECK-NEXT: @direct: kills-caller{{$}}
// CHECK-NEXT: @checked: kills-caller{{$}}

// A dynamic dispatch that may run a method without a body may do anything.
// CHECK-NEXT: @opaque_dispatcher: kills-caller{{$}}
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
    simulation.class.decl @cls id 1 {
      is_abstract = false, is_final = false, is_interface = false}
    simulation.class.method @cls_run of @cls implemented_by @method :
        (!simulation.context) -> () {
      is_final = false, is_pure = false, is_static = true,
      is_task = true, is_virtual = false, debug_name = "run"
    }
    simulation.class.method @cls_die of @cls slot 0 signature_id 1 implemented_by @vkill :
        (!simulation.context, !simulation.class_handle<@cls>, !simulation.process) -> () {
      is_final = false, is_pure = false, is_static = false,
      is_task = false, is_virtual = true, debug_name = "die"
    }

    simulation.func @actor(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 1 : i64} {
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
        attributes {entry_kind = 12 : i32, code_unit_id = 2 : i64} {
      simulation.task.call @inner(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @inner(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 3 : i64} {
      simulation.call @helper(%ctx) : (!simulation.context) -> ()
      %ended = simulation.termination.requested %ctx
      cf.cond_br %ended, ^end, ^end
    ^end:
      simulation.return
    }

    simulation.func private @helper(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 4 : i64} {
      %verbosity = arith.constant 1 : i32
      simulation.finish %ctx, %verbosity
      simulation.return
    }

    simulation.func private @waits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 5 : i64} {
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      simulation.return
    }

    simulation.func private @calls_waits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 6 : i64} {
      simulation.task.call @waits(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @unscoped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 7 : i64} {
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "%m"
      simulation.display %ctx to %stdout(%format) newline = true radix = <decimal> flags = [0] : !simulation.bytes
      simulation.return
    }

    simulation.func private @calls_unscoped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 8 : i64} {
      simulation.task.call @unscoped(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @ping(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 9 : i64} {
      simulation.task.call @pong(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @pong(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 10 : i64} {
      simulation.task.call @ping(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @self(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 11 : i64} {
      simulation.task.call @self(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @calls_ping(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 12 : i64} {
      simulation.task.call @ping(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 13 : i64} {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @wrap(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 14 : i64} {
      simulation.call @die(%ctx, %target) : (!simulation.context, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @pauser(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 15 : i64} {
      simulation.process.control suspend %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @method(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 16 : i64} {
      simulation.return
    }

    simulation.func private @unresolved(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32, code_unit_id = 17 : i64} {
      simulation.task.call @external(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @dispatcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@cls> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 19 : i64} {
      simulation.class.virtual_call %this[@cls_die] slot 0 signature_id 1 (%target) : (!simulation.class_handle<@cls>, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @vkill(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@cls> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 18 : i64} {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @direct(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@cls> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 21 : i64} {
      simulation.class.direct_call @vkill %this(%target) : (!simulation.class_handle<@cls>, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @checked(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %bits: i32 {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 20 : i64} {
      %status = runtime.status.from_bits %bits
      simulation.status.check %status caller_kill
      simulation.return
    }

    simulation.func private @external(
        !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 12 : i32}
  }

  simulation.design @opaque_method {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "opaque_dispatcher"
    simulation.class.decl @box id 1 {
      is_abstract = false, is_final = false, is_interface = false}
    simulation.class.method @box_run of @box slot 0 signature_id 1 implemented_by @opaque :
        (!simulation.context, !simulation.class_handle<@box>) -> () {
      is_final = false, is_pure = false, is_static = false,
      is_task = false, is_virtual = true, debug_name = "run"
    }

    simulation.func private @opaque_dispatcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@box> {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 1 : i64} {
      simulation.class.virtual_call %this[@box_run] slot 0 signature_id 1 () : (!simulation.class_handle<@box>) -> ()
      simulation.return
    }

    simulation.func private @opaque(
        !simulation.context {simulation.capture_kind = 0 : i32},
        !simulation.class_handle<@box> {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32}
  }
}
