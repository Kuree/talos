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
    // CHECK-SAME: %[[PRIV:[^ :]+]]: !simulation.ref<i8>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.store %[[B]] to %[[PRIV]] : i8, !simulation.ref<i8>
    // CHECK-NEXT: %[[FIRST:.+]] = simulation.ref.load %[[PRIV]]
    // CHECK-NEXT: %[[SUM:.+]] = arith.addi %[[FIRST]], %[[FIRST]]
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
    // CHECK: %[[ORIG:.+]] = simulation.context.storage %{{.+}}[0]
    // CHECK: %[[INIT:.+]] = simulation.ref.load %[[ORIG]]
    // CHECK: %[[ALLOC:.+]] = simulation.ref.alloc %[[INIT]]
    // CHECK: simulation.call @g.__private(%{{.+}}, %{{.+}}, %[[ALLOC]])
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

// The function calls another one that names the variable: both share the
// evaluation's single private copy so the callee reads what the caller wrote
// without modifying design state (IEEE 1800-2023 4.4.2.9, 13.4.2).

module {
  simulation.design @callee_reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 static hierarchy "top.f.b" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.peek"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    // CHECK-LABEL: simulation.func private @peek.__private(
    // CHECK-SAME: %[[PPRIV:[^ :]+]]: !simulation.ref<i8>
    // CHECK-NOT: simulation.context.storage
    // CHECK: %[[PVAL:.+]] = simulation.ref.load %[[PPRIV]]
    // CHECK-NEXT: simulation.return %[[PVAL]]
    simulation.func private @peek(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i8
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %value = simulation.ref.load %variable : !simulation.ref<i8> -> i8
      simulation.return %value : i8
    }
    // CHECK-LABEL: simulation.func private @f.__private(
    // CHECK-SAME: %[[FB:[^ :]+]]: i8
    // CHECK-SAME: %[[FPRIV:[^ :]+]]: !simulation.ref<i8>
    // CHECK: simulation.ref.store %[[FB]] to %[[FPRIV]]
    // CHECK-NEXT: simulation.call @peek.__private(%{{.+}}, %[[FPRIV]])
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
    // CHECK-SAME: %[[C:[^ :]+]]: !simulation.ref<i8>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.store %{{.+}} to %[[C]]
    // CHECK: %[[VAL:.+]] = simulation.ref.load %[[C]]
    // CHECK-NEXT: simulation.return %[[VAL]]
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
    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[STOR:.+]] = simulation.context.storage %{{.+}}[1]
    // CHECK: %[[RETAINED:.+]] = simulation.ref.load %[[STOR]]
    // CHECK: %[[LOCAL:.+]] = simulation.ref.alloc %[[RETAINED]]
    // CHECK: simulation.call @f.__private(%{{.+}}, %{{.+}}, %[[LOCAL]])
    // CHECK: simulation.call @f.__private(%{{.+}}, %{{.+}}, %[[LOCAL]])
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %which = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %v1 = simulation.call @f(%ctx, %which) : (!simulation.context, i1) -> i8
      %v2 = simulation.call @f(%ctx, %which) : (!simulation.context, i1) -> i8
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
    // CHECK-SAME: %[[QP:[^ :]+]]: !simulation.ref<!simulation.queue<i32, 0>>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.store %{{.+}} to %[[QP]]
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
    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[Q:.+]] = simulation.context.storage %arg0[0]
    // CHECK: %[[RETAINED:.+]] = simulation.ref.load %[[Q]]
    // CHECK: %[[COPY:.+]] = simulation.container.clone %[[RETAINED]]
    // CHECK: %[[QLOCAL:.+]] = simulation.ref.alloc %[[COPY]]
    // CHECK: simulation.call @f.__private(%arg0, %{{.+}}, %{{.+}}, %[[QLOCAL]])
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
      // expected-note @below {{it happens here}}
      simulation.ref.store %b to %v : i8, !simulation.ref<i8>
      simulation.return
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %one = arith.constant 1 : i8
      // expected-error @below {{this changes 'top.v', which is not allowed in the Postponed region}}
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
    // CHECK-SAME: %[[TPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.store %{{.+}} to %[[TPRIV]]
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
    // CHECK: %[[TALLOC:.+]] = simulation.ref.alloc
    // CHECK: simulation.task.call @t.__private(%{{.+}}, %{{.+}}, %[[TALLOC]]) arguments 3 to ^bb1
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

// A static task called in the Postponed region shares its evaluation's private
// copy with a direct callee that reads its static formal argument.

module {
  simulation.design @task_callee_reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.t.a" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.peek"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.report"
    // CHECK-LABEL: simulation.func private @peek.__private(
    // CHECK-SAME: %[[TPPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.load %[[TPPRIV]]
    simulation.func private @peek(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %arg = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %v = simulation.ref.load %arg : !simulation.ref<i32> -> i32
      simulation.return %v : i32
    }
    // CHECK-LABEL: simulation.func private @t.__private(
    // CHECK-SAME: %[[TTPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK: simulation.call @peek.__private(%{{.+}}, %[[TTPRIV]])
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
      simulation.task.call @t(%ctx, %one) arguments 2 to ^done : !simulation.context, i32
    ^done:
      simulation.return
    }
  }
}

// -----

// A persistent $monitor allocates a fresh private copy at the start of each
// evaluation iteration (after monitor.current), not once at process entry.

module {
  simulation.design @monitor_loop {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.next.n" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.next"
    simulation.code_unit.decl 2 in 0 fork hierarchy "top.monitor"
    simulation.func private @next(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %c1 = arith.constant 1 : i32
      %n = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %v = simulation.ref.load %n : !simulation.ref<i32> -> i32
      %inc = arith.addi %v, %c1 : i32
      simulation.ref.store %inc to %n : i32, !simulation.ref<i32>
      simulation.return %inc : i32
    }
    // CHECK-LABEL: simulation.func @monitor(
    // CHECK-NEXT: cf.br ^bb1
    // CHECK: ^bb1:
    // CHECK-NEXT: %[[CUR:.+]] = simulation.monitor.current
    // CHECK-NEXT: cf.cond_br %[[CUR]], ^bb2, ^bb3
    // CHECK: ^bb2:
    // CHECK: %[[MSTOR:.+]] = simulation.context.storage %{{.+}}[0]
    // CHECK: %[[MINIT:.+]] = simulation.ref.load %[[MSTOR]]
    // CHECK: %[[MPRIV:.+]] = simulation.ref.alloc %[[MINIT]]
    // CHECK: simulation.call @next.__private(%{{.+}}, %[[MPRIV]])
    // CHECK: simulation.call @next.__private(%{{.+}}, %[[MPRIV]])
    simulation.func @monitor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 13 : i32, home_region = 16 : i32}> {
      cf.br ^dispatch
    ^dispatch:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^body, ^done
    ^body:
      %a = simulation.call @next(%ctx) : (!simulation.context) -> i32
      %b = simulation.call @next(%ctx) : (!simulation.context) -> i32
      simulation.suspend.forever to ^dispatch <{resume_region = 16 : i32}>
    ^done:
      simulation.return
    }
  }
}

// -----

// A $monitor copies the containers that a call may write after
// `observer.reads_begin` and reports the original ones, so that later changes of
// them wake the monitor (IEEE 1800-2023 4.4.2.9, 21.2.3).

module {
  simulation.design @monitor_observer_dependencies {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.inc.v" {simulation.subroutine_storage}
    simulation.storage.decl 1 in 0 : !simulation.queue<i32, 0> static hierarchy "top.inc.q" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.inc"
    simulation.code_unit.decl 2 in 0 fork hierarchy "top.monitor"
    simulation.code_unit.decl 3 in 0 observer hierarchy "top.monitor.obs"
    simulation.func private @inc(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0, 1>} {
      %c1 = arith.constant 1 : i32
      %v = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %cur = simulation.ref.load %v : !simulation.ref<i32> -> i32
      %next = arith.addi %cur, %c1 : i32
      simulation.ref.store %next to %v : i32, !simulation.ref<i32>
      %q = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.queue<i32, 0>>
      %qv = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      simulation.ref.store %qv to %q : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      simulation.return %next : i32
    }
    simulation.func private @obs(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1
        <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
      %true = arith.constant true
      simulation.return %true : i1
    }
    // CHECK-LABEL: simulation.func @monitor(
    // CHECK: simulation.observer.reads_begin
    // CHECK: %[[MQ:.+]] = simulation.context.storage %{{.+}}[1]
    // CHECK: %[[MQV:.+]] = simulation.ref.load %[[MQ]]
    // CHECK: %[[MW:.+]] = simulation.managed.watch container_size %[[MQV]]
    // CHECK: simulation.observer.managed_read %{{.+}}, %[[MW]]
    // CHECK: simulation.container.clone %[[MQV]]
    simulation.func @monitor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 13 : i32, home_region = 16 : i32}>
        attributes {simulation.persistent_monitor} {
      cf.br ^dispatch
    ^dispatch:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^body, ^done
    ^body:
      simulation.observer.reads_begin %ctx
      %val = simulation.call @inc(%ctx) : (!simulation.context) -> i32
      %false = arith.constant false
      %null = simulation.managed.watch.null
      %obs = simulation.observer.bind @obs values(%null : !simulation.managed_watch) captures 0 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^dispatch <{resume_region = 16 : i32}> : !simulation.observer<i1>, i1
    ^done:
      simulation.return
    }
  }
}

// -----

// A non-owner function that passes a privatized static variable to a read-only
// ref / const ref callee forwards the evaluation's private copy so the alias
// reads the updated private value without touching design state
// (IEEE 1800-2023 4.4.2.9, 13.5.2, 21.2.2).

module {
  simulation.design @const_ref_alias {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.f.k" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.inspect"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.read"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.strobe"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %c2 = arith.constant 2 : i32
      %k = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %cur = simulation.ref.load %k : !simulation.ref<i32> -> i32
      %next = arith.addi %cur, %c2 : i32
      simulation.ref.store %next to %k : i32, !simulation.ref<i32>
      simulation.return %next : i32
    }
    simulation.func private @inspect(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %val = simulation.argument_ref.load %v : !simulation.argument_ref<i32> -> i32
      simulation.return %val : i32
    }
    // CHECK-LABEL: simulation.func private @read.__private(
    // CHECK-SAME: %[[RPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.call @f.__private(%{{.+}}, %[[RPRIV]])
    // CHECK: %[[REF:.+]] = simulation.argument_ref.from_ref %[[RPRIV]]
    // CHECK: simulation.call @inspect(%{{.+}}, %[[REF]])
    simulation.func private @read(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %k = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %unused = simulation.call @f(%ctx) : (!simulation.context) -> i32
      %ref = simulation.argument_ref.from_ref %k : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %val = simulation.call @inspect(%ctx, %ref) : (!simulation.context, !simulation.argument_ref<i32>) -> i32
      simulation.return %val : i32
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %val = simulation.call @read(%ctx) : (!simulation.context) -> i32
      simulation.return
    }
  }
}

// -----

// A non-owner function that passes another function's static variable to a
// mutating ref callee must keep the original design storage reference so the
// postponed read-only verifier rejects the write (IEEE 1800-2023 4.4.2.9).

module {
  simulation.design @mutating_ref_alias {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.f.k" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.mutate"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.bad"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.strobe"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %c2 = arith.constant 2 : i32
      %k = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %cur = simulation.ref.load %k : !simulation.ref<i32> -> i32
      %next = arith.addi %cur, %c2 : i32
      simulation.ref.store %next to %k : i32, !simulation.ref<i32>
      simulation.return %next : i32
    }
    simulation.func private @mutate(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %c9 = arith.constant 9 : i32
      // expected-note @below {{it happens here}}
      simulation.argument_ref.store %c9 to %v : i32, !simulation.argument_ref<i32>
      simulation.return
    }
    simulation.func private @bad(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %k = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %unused = simulation.call @f(%ctx) : (!simulation.context) -> i32
      %ref = simulation.argument_ref.from_ref %k : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      simulation.call @mutate(%ctx, %ref) : (!simulation.context, !simulation.argument_ref<i32>) -> ()
      simulation.return
    }
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      // expected-error @below {{this changes 'top.f.k', which is not allowed in the Postponed region}}
      simulation.call @bad(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
  }
}

// -----

// A virtual method call in a read-only postponed evaluation dispatches through
// guarded concrete-class checks so private storage references reach overrides
// that call static helpers while preserving null-handle failure (IEEE
// 1800-2023 4.4.2.9, 8.4, 8.20, 13.4.2).

module {
  simulation.design @virtual_dispatch_private_copies {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.step.k" {simulation.subroutine_storage}
    simulation.storage.decl 1 in 0 : !simulation.class_handle<@Base> design hierarchy "top.obj"
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @Derived id 2 extends @Base <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.code_unit.decl 1 in 0 function hierarchy "top.step"
    simulation.code_unit.decl 2 in 0 function hierarchy "Base.get"
    simulation.code_unit.decl 3 in 0 function hierarchy "Derived.get"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.strobe"
    simulation.class.method @Base_get of @Base slot 0 signature_id 11 implemented_by @base_get : (!simulation.context, !simulation.class_handle<@Base>) -> i32 <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @Derived_get of @Derived slot 0 signature_id 11 implemented_by @derived_get : (!simulation.context, !simulation.class_handle<@Derived>) -> i32 <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>

    // CHECK-LABEL: simulation.func private @step.__private(
    // CHECK-SAME: %[[SPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.store %{{.+}} to %[[SPRIV]]
    simulation.func private @step(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %c1 = arith.constant 1 : i32
      %k = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %cur = simulation.ref.load %k : !simulation.ref<i32> -> i32
      %next = arith.addi %cur, %c1 : i32
      simulation.ref.store %next to %k : i32, !simulation.ref<i32>
      simulation.return %next : i32
    }

    simulation.func private @base_get(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %this: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %c10 = arith.constant 10 : i32
      simulation.return %c10 : i32
    }

    // CHECK-LABEL: simulation.func private @derived_get.__private(
    // CHECK-SAME: %[[DPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK: simulation.call @step.__private(%{{.+}}, %[[DPRIV]])
    simulation.func private @derived_get(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %this: !simulation.class_handle<@Derived> {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %v = simulation.call @step(%ctx) : (!simulation.context) -> i32
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[VALLOC:.+]] = simulation.ref.alloc
    // CHECK: %[[OBJ:.+]] = simulation.ref.load
    // CHECK: %[[ISNULL:.+]] = simulation.managed.is_null %[[OBJ]]
    // CHECK: cf.cond_br %[[ISNULL]]
    // CHECK: %[[NULL:.+]] = simulation.class.null : !simulation.class_handle<@Base>
    // CHECK: simulation.class.virtual_call %[[NULL]][@Base_get]
    // CHECK: %[[CAST:.+]] = simulation.class.cast %[[OBJ]] : !simulation.class_handle<@Base> to !simulation.class_handle<@Derived>
    // CHECK: simulation.class.direct_call @derived_get.__private %[[CAST]](%[[VALLOC]])
    // CHECK: simulation.class.direct_call @base_get %[[OBJ]]()
    // CHECK: simulation.class.is_instance %[[OBJ]] is @Derived
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %slot = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.class_handle<@Base>>
      %obj = simulation.ref.load %slot : !simulation.ref<!simulation.class_handle<@Base>> -> !simulation.class_handle<@Base>
      %v = simulation.class.virtual_call %obj[@Base_get] slot 0 signature_id 11() : (!simulation.class_handle<@Base>) -> i32
      simulation.return
    }
  }
}

// -----

// A reference to an entry of an associative array makes the entry (7.8.7). For
// a $strobe the function makes it in a private copy of the variable, directly
// in the array (4.4.2.9). An initial process makes it in the variable.

!ctx = !simulation.context
!assoc = !simulation.assoc_array<i32, i32, true, false>
module {
  simulation.design @made_entry {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !assoc design hierarchy "top.map"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.initial"
    // CHECK-LABEL: simulation.design @made_entry
    // CHECK-LABEL: simulation.func private @get(
    // CHECK: simulation.argument_ref.store
    // CHECK-NOT: makes_referenced_element
    // CHECK-LABEL: simulation.func private @get.__private(
    // CHECK-SAME: %[[MAP:[^ :]+]]: !simulation.ref<!simulation.assoc_array
    // CHECK: %[[ARRAY:.+]] = simulation.ref.load %[[MAP]]
    // CHECK-NOT: simulation.argument_ref.store
    // CHECK: simulation.assoc.write %[[ARRAY]]
    // CHECK-NOT: simulation.argument_ref.store
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %key: i32 {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %zero = arith.constant 0 : i32
      %map = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      %array = simulation.ref.load %map : !simulation.ref<!assoc> -> !assoc
      %owner = simulation.argument_ref.from_ref %map : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      %path = simulation.reference_path.assoc %ctx, %array[%key] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<i32>
      %entry = simulation.argument_ref.from_path %path : !simulation.reference_path<i32> -> !simulation.argument_ref<i32>
      simulation.argument_ref.store %zero to %entry {simulation.makes_referenced_element} : i32, !simulation.argument_ref<i32>
      %value = simulation.argument_ref.load %entry : !simulation.argument_ref<i32> -> i32
      simulation.return %value : i32
    }
    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[COPY:.+]] = simulation.ref.alloc
    // CHECK: simulation.call @get.__private(%{{.+}}, %{{.+}}, %[[COPY]])
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %key = arith.constant 3 : i32
      %value = simulation.call @get(%ctx, %key) : (!ctx, i32) -> i32
      simulation.return
    }
    // CHECK-LABEL: simulation.func @initial(
    // CHECK: simulation.call @get(
    simulation.func @initial(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %key = arith.constant 3 : i32
      %value = simulation.call @get(%ctx, %key) : (!ctx, i32) -> i32
      simulation.return
    }
  }
}

// -----

// The caller gives a reference to its copy where the entry is made through a
// reference argument (13.5.2).

!ctx = !simulation.context
!assoc = !simulation.assoc_array<i32, i32, true, false>
module {
  simulation.design @made_entry_argument {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !assoc design hierarchy "top.map"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %owner: !simulation.argument_ref<!assoc> {simulation.capture_kind = 1 : i32}, %key: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %zero = arith.constant 0 : i32
      %array = simulation.argument_ref.load %owner : !simulation.argument_ref<!assoc> -> !assoc
      %path = simulation.reference_path.assoc %ctx, %array[%key] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<i32>
      %entry = simulation.argument_ref.from_path %path : !simulation.reference_path<i32> -> !simulation.argument_ref<i32>
      simulation.argument_ref.store %zero to %entry {simulation.makes_referenced_element} : i32, !simulation.argument_ref<i32>
      simulation.return
    }
    // CHECK-LABEL: simulation.design @made_entry_argument
    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[MAP:.+]] = simulation.context.storage
    // CHECK: %[[VALUE:.+]] = simulation.ref.load %[[MAP]]
    // CHECK: %[[CLONE:.+]] = simulation.container.clone %[[VALUE]]
    // CHECK: %[[COPY:.+]] = simulation.ref.alloc %[[CLONE]]
    // CHECK: %[[OWNER:.+]] = simulation.argument_ref.from_ref %[[COPY]]
    // CHECK: simulation.call @get(%{{.+}}, %[[OWNER]], %{{.+}})
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %key = arith.constant 3 : i32
      %map = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      %owner = simulation.argument_ref.from_ref %map : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      simulation.call @get(%ctx, %owner, %key) : (!ctx, !simulation.argument_ref<!assoc>, i32) -> ()
      simulation.return
    }
  }
}

// -----

// An unused captured descriptor parameter propagated onto an intermediate
// callee does not block privatizing a callee's static return variable for a
// Postponed evaluation.

module {
  simulation.design @unused_captured_descriptor {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.latency.latency" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.latency"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.helper"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    // CHECK-LABEL: simulation.func private @latency.__private(
    // CHECK-SAME: %[[LPRIV:[^ :]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.context.storage
    // CHECK: simulation.ref.store %{{.+}} to %[[LPRIV]]
    simulation.func private @latency(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i32 {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %ret = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %x to %ret : i32, !simulation.ref<i32>
      %v = simulation.ref.load %ret : !simulation.ref<i32> -> i32
      simulation.return %v : i32
    }
    // CHECK-LABEL: simulation.func private @helper.__private(
    // CHECK: simulation.call @latency.__private(
    simulation.func private @helper(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %unused: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i32
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %c2 = arith.constant 2 : i32
      %v = simulation.call @latency(%ctx, %c2) : (!simulation.context, i32) -> i32
      simulation.return %v : i32
    }
    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[ORIG:.+]] = simulation.context.storage %{{.+}}[0]
    // CHECK: %[[INIT:.+]] = simulation.ref.load %[[ORIG]]
    // CHECK: %[[ALLOC:.+]] = simulation.ref.alloc %[[INIT]]
    // CHECK: simulation.call @helper.__private(%{{.+}}, %[[ALLOC]], %[[ALLOC]])
    simulation.func @strobe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %ret = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %v = simulation.call @helper(%ctx, %ret) : (!simulation.context, !simulation.ref<i32>) -> i32
      simulation.return
    }
  }
}

// -----

// A net delay evaluator writes the real static variables of the functions it
// calls so later evaluations, other callers, dumps and VPI see them (IEEE
// 1800-2023 13.4.1, 13.4.2, 28.16).

module {
  simulation.design @net_delay_writes_real {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.latency.latency" {simulation.subroutine_storage}
    simulation.net.decl 0 in 0 : !simulation.logic<1> design hierarchy "top.y"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.latency"
    simulation.code_unit.decl 2 in 0 observer hierarchy "top.y.$delay"
    simulation.code_unit.decl 3 in 0 observer hierarchy "top.y.$delay_evaluator"
    simulation.code_unit.decl 4 in 0 root_initializer hierarchy "$root"
    // CHECK-LABEL: simulation.design @net_delay_writes_real
    // CHECK-NOT: @latency.__private
    // CHECK-NOT: @delay_eval.__private
    // CHECK-LABEL: simulation.func private @delay_binding(
    // CHECK-NOT: simulation.ref.alloc
    // CHECK: simulation.call @delay_eval(
    simulation.func private @latency(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i32 {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %ret = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %x to %ret : i32, !simulation.ref<i32>
      %v = simulation.ref.load %ret : !simulation.ref<i32> -> i32
      simulation.return %v : i32
    }
    simulation.func private @delay_eval(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i192
        <{code_unit_id = 2 : i64, entry_kind = 14 : i32}> {
      %c2 = arith.constant 2 : i32
      %v = simulation.call @latency(%ctx, %c2) : (!simulation.context, i32) -> i32
      %t = arith.extui %v : i32 to i192
      simulation.return %t : i192
    }
    simulation.func private @delay_binding(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i192
        <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
      %v = simulation.call @delay_eval(%ctx) : (!simulation.context) -> i192
      simulation.return %v : i192
    }
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 0 : i32}> {
      %net = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<1>>
      simulation.net.attach_delay_evaluator %ctx, %net using @delay_binding id 3 : !simulation.net<!simulation.logic<1>>
      simulation.return
    }
  }
}
