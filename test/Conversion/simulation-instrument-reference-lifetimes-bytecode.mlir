// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes,talos-sim-instrument-reference-lifetimes{bytecode-local=true})))' | FileCheck %s --check-prefix=BYTECODE
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes,talos-sim-instrument-reference-lifetimes{bytecode-local=true},talos-sim-erase-bytecode-owner-releases)))' | FileCheck %s --check-prefix=NATIVE

// IEEE 1800-2023 6.21, 13.3.1: automatic storage ends with its activation.
// Native lowering keeps private local storage on the invocation's stack;
// bytecode keeps every automatic on the heap, so its pipeline also releases
// that storage after its last use. Those releases are bytecode-only, placed
// after the releases both tiers keep: once bytecode is frozen they are erased
// with the edge blocks that held them, and native lowering sees exactly what
// it saw before, the private allocation unreleased and uninstrumented.
// Storage a call can reach is released in both tiers.

module {
  simulation.design @bytecode_lifetimes {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "bytecode_lifetimes.private"
    simulation.code_unit.decl 2 in 0 function hierarchy "bytecode_lifetimes.observe"
    simulation.code_unit.decl 3 in 0 function hierarchy "bytecode_lifetimes.shared"
    simulation.code_unit.decl 4 in 0 function hierarchy "bytecode_lifetimes.edge"

    simulation.func @private(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %initial: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %local = simulation.ref.alloc %initial :
          i64 -> !simulation.ref<i64>
      %value = simulation.ref.load %local : !simulation.ref<i64> -> i64
      simulation.return
    }

    simulation.func @observe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %reference: !simulation.ref<i64> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %value = simulation.ref.load %reference : !simulation.ref<i64> -> i64
      simulation.return
    }

    simulation.func @shared(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %initial: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %local = simulation.ref.alloc %initial :
          i64 -> !simulation.ref<i64>
      simulation.call @observe(%ctx, %local) : (!simulation.context, !simulation.ref<i64>) -> ()
      simulation.return
    }

    // Both die on the edge into ^skipped, so each tier splits that edge.
    simulation.func @edge(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %initial: i64 {simulation.capture_kind = 2 : i32},
        %flag: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %local = simulation.ref.alloc %initial :
          i64 -> !simulation.ref<i64>
      %shared = simulation.ref.alloc %initial :
          i64 -> !simulation.ref<i64>
      cf.cond_br %flag, ^used, ^skipped
    ^used:
      %value = simulation.ref.load %local : !simulation.ref<i64> -> i64
      simulation.call @observe(%ctx, %shared) : (!simulation.context, !simulation.ref<i64>) -> ()
      cf.br ^done
    ^skipped:
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}

// BYTECODE-LABEL: simulation.func @private
// BYTECODE: %[[PRIVATE:.*]] = simulation.ref.alloc
// BYTECODE-SAME: {native.bytecode_owner_release}
// BYTECODE-NOT: native.owner_release_instrumented
// BYTECODE: simulation.ref.load %[[PRIVATE]]
// BYTECODE-NEXT: simulation.ref.release_owner %[[PRIVATE]] {native.bytecode_owner_release}
// BYTECODE-NEXT: simulation.return

// BYTECODE-LABEL: simulation.func @shared
// BYTECODE: %[[SHARED:.*]] = simulation.ref.alloc
// BYTECODE-SAME: native.owner_release_instrumented
// BYTECODE: simulation.call @observe
// BYTECODE-NEXT: simulation.ref.release_owner %[[SHARED]]
// BYTECODE-NOT: native.bytecode_owner_release
// BYTECODE-NEXT: simulation.return

// BYTECODE-LABEL: simulation.func @edge
// BYTECODE: %[[LOCAL:.*]] = simulation.ref.alloc %{{.*}} {native.bytecode_owner_release}
// BYTECODE: %[[EDGE_SHARED:.*]] = simulation.ref.alloc %{{.*}} {native.owner_release_instrumented}
// BYTECODE: cf.cond_br %{{.*}}, ^{{.*}}, ^[[BYTECODE_EDGE:bb[0-9]+]](%[[EDGE_SHARED]], %[[LOCAL]] :
// BYTECODE: simulation.call @observe
// BYTECODE-NEXT: simulation.ref.release_owner %[[EDGE_SHARED]] :
// BYTECODE-NEXT: simulation.ref.release_owner %[[LOCAL]] {native.bytecode_owner_release}
// BYTECODE: ^[[NATIVE_EDGE:bb[0-9]+]](%[[NATIVE_OWNER:.*]]: !simulation.ref<i64>):
// BYTECODE-NEXT: simulation.ref.release_owner %[[NATIVE_OWNER]] :
// BYTECODE: ^[[BYTECODE_EDGE]](%[[FORWARDED:.*]]: !simulation.ref<i64>, %[[BYTECODE_OWNER:.*]]: !simulation.ref<i64>):
// BYTECODE-NEXT: simulation.ref.release_owner %[[BYTECODE_OWNER]] {native.bytecode_owner_release}
// BYTECODE-NEXT: cf.br ^[[NATIVE_EDGE]](%[[FORWARDED]] : !simulation.ref<i64>) {native.bytecode_owner_release}

// NATIVE-LABEL: simulation.func @private
// NATIVE: simulation.ref.load
// NATIVE-NOT: simulation.ref.release_owner
// NATIVE-NEXT: simulation.return

// NATIVE-LABEL: simulation.func @shared
// NATIVE: simulation.call @observe
// NATIVE-NEXT: simulation.ref.release_owner
// NATIVE-NEXT: simulation.return

// NATIVE-LABEL: simulation.func @edge
// NATIVE: simulation.ref.alloc %{{[^ ]*}} : i64
// NATIVE: %[[NATIVE_SHARED:.*]] = simulation.ref.alloc %{{.*}} {native.owner_release_instrumented}
// NATIVE: cf.cond_br %{{.*}}, ^{{.*}}, ^[[EDGE:bb[0-9]+]](%[[NATIVE_SHARED]] : !simulation.ref<i64>)
// NATIVE-NOT: bytecode_owner_release
// NATIVE: ^[[EDGE]](%[[OWNER:.*]]: !simulation.ref<i64>):
// NATIVE-NEXT: simulation.ref.release_owner %[[OWNER]] :
// NATIVE-NEXT: cf.br
// NATIVE-NEXT: }
