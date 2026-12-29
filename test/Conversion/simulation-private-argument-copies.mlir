// RUN: talos-opt %s --talos-sim-private-argument-copies --split-input-file --verify-diagnostics | FileCheck %s

// The argument b of the static function f is a variable of the design. A call
// in a $strobe has a private one, since nothing writes in the Postponed region
// (IEEE 1800-2023 4.4.2.9, 13.4.2), also below another function. A call of an
// initial process stores its argument.

module {
  simulation.design @strobe {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 static hierarchy "top.f.b" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.g"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.initial"
    // CHECK-LABEL: simulation.func private @f(
    // CHECK: simulation.ref.store %{{.+}} to %{{.+}} : i8, !simulation.ref<i8>
    // CHECK-LABEL: simulation.func private @f.__private(
    // CHECK-SAME: %[[B:[^ :]+]]: i8
    // CHECK-NEXT: %[[SUM:.+]] = arith.addi %[[B]], %[[B]]
    // CHECK-NEXT: simulation.return %[[SUM]]
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      simulation.ref.store %b to %variable : i8, !simulation.ref<i8>
      %first = simulation.ref.load %variable : !simulation.ref<i8> -> i8
      %sum = arith.addi %first, %first : i8
      simulation.return %sum : i8
    }
    // CHECK-LABEL: simulation.func private @g(
    // CHECK: simulation.call @f(
    // CHECK-LABEL: simulation.func private @g.__private(
    // CHECK: simulation.call @f.__private(
    simulation.func private @g(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %value = simulation.call @f(%ctx, %b) : (!simulation.context, i8) -> i8
      simulation.return %value : i8
    }
    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: simulation.call @g.__private(
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i8
      %value = simulation.call @g(%ctx, %one) : (!simulation.context, i8) -> i8
      simulation.return
    }
    // CHECK-LABEL: simulation.func @initial(
    // CHECK: simulation.call @g(
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %one = arith.constant 1 : i8
      %value = simulation.call @g(%ctx, %one) : (!simulation.context, i8) -> i8
      simulation.return
    }
  }
}

// -----

// The function calls another one that names the variable, so that a private
// argument would show.

module {
  simulation.design @callee_reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 static hierarchy "top.f.b" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.peek"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    simulation.func private @peek(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i8
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %value = simulation.ref.load %variable : !simulation.ref<i8> -> i8
      simulation.return %value : i8
    }
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      simulation.ref.store %b to %variable : i8, !simulation.ref<i8>
      %value = simulation.call @peek(%ctx) : (!simulation.context) -> i8
      simulation.return %value : i8
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i8
      // expected-error @below {{the static function 'f' can't be called where nothing may be written, because code that it calls uses its argument 'top.f.b'}}
      %value = simulation.call @f(%ctx, %one) : (!simulation.context, i8) -> i8
      simulation.return
    }
  }
}

// -----

// A force holds against the call's store, and the function reads the forced
// value (10.6.2).

module {
  simulation.design @forced {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 static hierarchy "top.f.b" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.initial"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %one = arith.constant 1 : i8
      // expected-note @below {{the variable is overridden here}}
      simulation.override %b = %one assign false : !simulation.ref<i8>, i8
      simulation.return
    }
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      simulation.ref.store %b to %variable : i8, !simulation.ref<i8>
      %value = simulation.ref.load %variable : !simulation.ref<i8> -> i8
      simulation.return %value : i8
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i8
      // expected-error @below {{the static function 'f' can't be called where nothing may be written, because a force or a procedural continuous assignment holds its argument 'top.f.b'}}
      %value = simulation.call @f(%ctx, %one) : (!simulation.context, i8) -> i8
      simulation.return
    }
  }
}

// -----

// The output c keeps the value of the last call where the function doesn't
// assign it (IEEE 1800-2023 6.21), and its private variable has that value.

module {
  simulation.design @output {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 static hierarchy "top.f.b" {simulation.subroutine_storage}
    simulation.storage.decl 1 in 0 : i8 static hierarchy "top.f.c" {simulation.subroutine_storage}
    simulation.storage.decl 2 in 0 : i1 design hierarchy "top.s"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    // CHECK-LABEL: simulation.func private @f.__private(
    // CHECK-SAME: %[[CTX:[^ :]+]]: !simulation.context
    // CHECK-SAME: %[[B:[^ :]+]]: i1
    // CHECK: %[[C:.+]] = simulation.context.storage %[[CTX]][1]
    // CHECK: %[[RETAINED:.+]] = simulation.ref.load %[[C]]
    // CHECK: %[[RESULT:.+]] = arith.select %[[B]], %{{.+}}, %[[RETAINED]]
    // CHECK-NEXT: simulation.return %[[RESULT]]
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i1 {simulation.capture_kind = 1 : i32}) -> i8
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0, 1>} {
      %c = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      cf.cond_br %b, ^assign, ^exit
    ^assign:
      %one = arith.constant 1 : i8
      simulation.ref.store %one to %c : i8, !simulation.ref<i8>
      cf.br ^exit
    ^exit:
      %value = simulation.ref.load %c : !simulation.ref<i8> -> i8
      simulation.return %value : i8
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %which = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %value = simulation.call @f(%ctx, %which) : (!simulation.context, i1) -> i8
      simulation.return
    }
  }
}

// -----

// The private variable of a queue has its own elements (7.10).

module {
  simulation.design @queue {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> static hierarchy "top.f.q" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    // CHECK-LABEL: simulation.func private @f.__private(
    // CHECK: %[[Q:.+]] = simulation.context.storage %arg0[0]
    // CHECK: %[[RETAINED:.+]] = simulation.ref.load %[[Q]]
    // CHECK: %[[COPY:.+]] = simulation.container.clone %[[RETAINED]]
    // CHECK: arith.select %{{.+}}, %{{.+}}, %[[COPY]]
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i1 {simulation.capture_kind = 1 : i32}, %in: !simulation.queue<i32, 0> {simulation.capture_kind = 1 : i32}) -> !simulation.queue<i32, 0>
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.queue<i32, 0>>
      cf.cond_br %b, ^assign, ^exit
    ^assign:
      simulation.ref.store %in to %q : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      cf.br ^exit
    ^exit:
      %value = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      simulation.return %value : !simulation.queue<i32, 0>
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i1 {simulation.capture_kind = 1 : i32}, %in: !simulation.queue<i32, 0> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %value = simulation.call @f(%ctx, %b, %in) : (!simulation.context, i1, !simulation.queue<i32, 0>) -> !simulation.queue<i32, 0>
      simulation.return
    }
  }
}

// -----

// Any other store stays an error.

module {
  simulation.design @other_store {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 static hierarchy "top.f.b" {simulation.subroutine_storage}
    simulation.storage.decl 1 in 0 : i8 design hierarchy "top.v"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %argument = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      simulation.ref.store %b to %argument : i8, !simulation.ref<i8>
      %v = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      // expected-error @below {{is not permitted in a read-only postponed code unit}}
      simulation.ref.store %b to %v : i8, !simulation.ref<i8>
      simulation.return
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i8
      simulation.call @f(%ctx, %one) : (!simulation.context, i8) -> ()
      simulation.return
    }
  }
}

// -----

// A final deferred assertion calling a static task in the Postponed region
// uses a private copy of the task's static formal arguments (IEEE 1800-2023
// 4.4.2.9, 13.3.2, 16.4).

module {
  simulation.design @final_task {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.t.a" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.report"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.active"
    // CHECK-LABEL: simulation.func private @t(
    // CHECK: simulation.ref.store %{{.+}} to %{{.+}} : i32, !simulation.ref<i32>
    // CHECK-LABEL: simulation.func private @t.__private(
    // CHECK-NOT: simulation.ref.store
    // CHECK: simulation.return
    simulation.func private @t(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 12 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %arg = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %a to %arg : i32, !simulation.ref<i32>
      %v = simulation.ref.load %arg : !simulation.ref<i32> -> i32
      %s = arith.addi %v, %v : i32
      simulation.return
    }
    // CHECK-LABEL: simulation.func @report(
    // CHECK: simulation.task.call @t.__private(
    simulation.func @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i32
      simulation.task.call @t(%ctx, %one) arguments 2 to ^done : !simulation.context, i32
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func @active(
    // CHECK: simulation.task.call @t(
    simulation.func @active(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %one = arith.constant 1 : i32
      simulation.task.call @t(%ctx, %one) arguments 2 to ^done : !simulation.context, i32
    ^done:
      simulation.return
    }
  }
}

// -----

// A static task called in the Postponed region is refused if a subroutine it
// calls reads its static formal argument.

module {
  simulation.design @task_callee_reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.t.a" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.peek"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.report"
    simulation.func private @peek(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %arg = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %v = simulation.ref.load %arg : !simulation.ref<i32> -> i32
      simulation.return %v : i32
    }
    simulation.func private @t(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 12 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %arg = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %a to %arg : i32, !simulation.ref<i32>
      %v = simulation.call @peek(%ctx) : (!simulation.context) -> i32
      simulation.return
    }
    simulation.func @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i32
      // expected-error @below {{the static task 't' can't be called where nothing may be written, because code that it calls uses its argument 'top.t.a'}}
      simulation.task.call @t(%ctx, %one) arguments 2 to ^done : !simulation.context, i32
    ^done:
      simulation.return
    }
  }
}
