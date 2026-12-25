// RUN: talos-opt %s -split-input-file -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 9.7: status() tells whether a process has finished, and
// await() returns when it has. While either is used, an initial procedure that
// can finish, and that a handle can name, keeps its actor slot but must finish
// in the runtime. That does not hold for one without a handle, one that never
// finishes, or an always procedure.

// CHECK-LABEL: native-aot eligible=true
// CHECK-NOT: observed end
// CHECK: observed end @observed
// CHECK-NOT: observed end
module {
  simulation.design @status {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "plain"
    simulation.code_unit.decl 3 in 0 initial hierarchy "observed"
    simulation.code_unit.decl 4 in 0 initial hierarchy "endless"
    simulation.code_unit.decl 5 in 0 always hierarchy "repeating"
    simulation.code_unit.decl 6 in 0 initial hierarchy "observer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      %signal = simulation.ref.alloc %zero : !simulation.logic<1> -> !simulation.ref<!simulation.logic<1>>
      %null = simulation.process.null
      %handle = simulation.ref.alloc %null : !simulation.process -> !simulation.ref<!simulation.process>
      %plain = simulation.spawn @plain(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %observed = simulation.spawn @observed(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %endless = simulation.spawn @endless(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %repeating = simulation.spawn @repeating(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %observer = simulation.spawn @observer(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      simulation.return
    }
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      simulation.return
    }
    simulation.func private @observed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      simulation.return
    }
    simulation.func private @endless(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      cf.br ^wait
    }
    simulation.func private @repeating(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      cf.br ^wait
    }
    simulation.func private @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %p = simulation.ref.load %handle : !simulation.ref<!simulation.process> -> !simulation.process
      %s = simulation.process.status %p
      simulation.return
    }
  }
}

// -----

// CHECK-LABEL: native-aot eligible=true
// CHECK-NOT: observed end
// CHECK: observed end @observed
// CHECK-NOT: observed end
module {
  simulation.design @await {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "plain"
    simulation.code_unit.decl 3 in 0 initial hierarchy "observed"
    simulation.code_unit.decl 4 in 0 initial hierarchy "endless"
    simulation.code_unit.decl 5 in 0 always hierarchy "repeating"
    simulation.code_unit.decl 6 in 0 initial hierarchy "observer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      %signal = simulation.ref.alloc %zero : !simulation.logic<1> -> !simulation.ref<!simulation.logic<1>>
      %null = simulation.process.null
      %handle = simulation.ref.alloc %null : !simulation.process -> !simulation.ref<!simulation.process>
      %plain = simulation.spawn @plain(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %observed = simulation.spawn @observed(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %endless = simulation.spawn @endless(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %repeating = simulation.spawn @repeating(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %observer = simulation.spawn @observer(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      simulation.return
    }
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      simulation.return
    }
    simulation.func private @observed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      simulation.return
    }
    simulation.func private @endless(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      cf.br ^wait
    }
    simulation.func private @repeating(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      cf.br ^wait
    }
    simulation.func private @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %p = simulation.ref.load %handle : !simulation.ref<!simulation.process> -> !simulation.process
      simulation.suspend.await %p to ^joined
    ^joined:
      simulation.return
    }
  }
}

// -----

// CHECK-LABEL: native-aot eligible=true
// CHECK-NOT: observed end
module {
  simulation.design @none {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "plain"
    simulation.code_unit.decl 3 in 0 initial hierarchy "observed"
    simulation.code_unit.decl 4 in 0 initial hierarchy "endless"
    simulation.code_unit.decl 5 in 0 always hierarchy "repeating"
    simulation.code_unit.decl 6 in 0 initial hierarchy "observer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      %signal = simulation.ref.alloc %zero : !simulation.logic<1> -> !simulation.ref<!simulation.logic<1>>
      %null = simulation.process.null
      %handle = simulation.ref.alloc %null : !simulation.process -> !simulation.ref<!simulation.process>
      %plain = simulation.spawn @plain(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %observed = simulation.spawn @observed(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %endless = simulation.spawn @endless(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %repeating = simulation.spawn @repeating(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      %observer = simulation.spawn @observer(%ctx, %signal, %handle) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.process> -> !simulation.process
      simulation.return
    }
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      simulation.return
    }
    simulation.func private @observed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      simulation.return
    }
    simulation.func private @endless(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      cf.br ^wait
    }
    simulation.func private @repeating(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %handle : !simulation.process, !simulation.ref<!simulation.process>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %signal to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      cf.br ^wait
    }
    simulation.func private @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %signal: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32},
        %handle: !simulation.ref<!simulation.process> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      simulation.return
    }
  }
}
