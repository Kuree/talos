// RUN: talos-opt %s -split-input-file -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-native-aot-analysis)' 2>&1 | FileCheck %s

// IEEE 1800-2023 9.7, 18.13.4–5. Startup compares its identity and
// saves and restores the RNG through a call. A different process can be
// killed. Its handle and the controller stay with the runtime.
// CHECK-LABEL: native-aot eligible=true
// CHECK-NEXT: actor 0 @root
// CHECK-NEXT: actor 1 @peer
// CHECK-NOT: actor {{[0-9]+}} @controller
module {
  simulation.design @local {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "save"
    simulation.code_unit.decl 3 in 0 initial hierarchy "peer"
    simulation.code_unit.decl 4 in 0 initial hierarchy "controller"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %me = simulation.process.current
      %null = simulation.process.null
      %same = simulation.process.equal %me, %null
      simulation.call @save(%ctx) : (!simulation.context) -> ()
      %p = simulation.spawn @peer(%ctx) : !simulation.context -> !simulation.process
      %q = simulation.spawn @controller(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @save(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %p = simulation.process.current
      %s, %i = simulation.process.random_state %p
      simulation.process.set_random_state %p, %s, %i
      simulation.return
    }
    simulation.func private @peer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.return
    }
    simulation.func private @controller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %me = simulation.process.current
      simulation.process.control kill %me to ^done
    ^done:
      simulation.return
    }
  }
}

// -----

// A second lookup escapes from a helper. Killing a finished parent can
// still terminate its descendants (9.7).
// CHECK-LABEL: native-aot eligible=false
// CHECK-NOT: actor 0
module {
  simulation.design @escape {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "get"
    simulation.code_unit.decl 3 in 0 initial hierarchy "controller"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %me = simulation.process.current
      %other = simulation.call @get(%ctx) : (!simulation.context) -> !simulation.process
      %same = simulation.process.equal %me, %other
      %q = simulation.spawn @controller(%ctx, %other) : !simulation.context, !simulation.process -> !simulation.process
      simulation.return
    }
    simulation.func private @get(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> !simulation.process
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %p = simulation.process.current
      simulation.return %p : !simulation.process
    }
    simulation.func private @controller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.process.control kill %p to ^done
    ^done:
      simulation.return
    }
  }
}

// -----

// A spawn result can also expose a static actor to kill (9.7).
// CHECK-LABEL: native-aot eligible=false
// CHECK-NOT: actor 0
module {
  simulation.design @spawn_escape {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "target"
    simulation.code_unit.decl 3 in 0 initial hierarchy "controller"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %me = simulation.process.current
      %p = simulation.spawn @target(%ctx) : !simulation.context -> !simulation.process
      %q = simulation.spawn @controller(%ctx, %p) : !simulation.context, !simulation.process -> !simulation.process
      simulation.return
    }
    simulation.func private @target(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
    simulation.func private @controller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.process.control kill %p to ^done
    ^done:
      simulation.return
    }
  }
}
