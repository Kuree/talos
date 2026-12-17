// RUN: talos-opt %s --test-talos-local-storage='allocations=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: talos-opt %s --test-talos-activation-regions -o /dev/null 2>&1 | FileCheck %s --check-prefix=REGION
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=ENCODE

// Only bytecode releases a private slot (IEEE 1800-2023 6.21); native code
// keeps it on its stack. Analyses whose facts reach native code see such a
// release as the end of the slot: it stays local, its activation keeps its
// memory model, and a function that writes no design state stays read-only,
// as without the release.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"
} {
  simulation.design @bytecode_slot_releases {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "copy"
    simulation.code_unit.decl 2 in 0 function hierarchy "pick"
    simulation.code_unit.decl 3 in 0 function hierarchy "twice"

    simulation.func @pick(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i8 {simulation.capture_kind = 2 : i32}) -> i8 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %slot = simulation.ref.alloc %x {native.bytecode_owner_release} : i8 -> !simulation.ref<i8>
      %value = simulation.ref.load %slot : !simulation.ref<i8> -> i8
      simulation.ref.release_owner %slot {native.bytecode_owner_release} : !simulation.ref<i8>
      simulation.return %value : i8
    }

    simulation.func @twice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: f64 {simulation.capture_kind = 2 : i32}) -> f64 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %slot = simulation.ref.alloc %x {native.bytecode_owner_release} : f64 -> !simulation.ref<f64>
      %sum = arith.addf %x, %x : f64
      simulation.ref.store %sum to %slot : f64, !simulation.ref<f64>
      %value = simulation.ref.load %slot : !simulation.ref<f64> -> f64
      simulation.ref.release_owner %slot {native.bytecode_owner_release} : !simulation.ref<f64>
      simulation.return %value : f64
    }

    simulation.func @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %value = simulation.ref.load %in : !simulation.ref<i8> -> i8
      %slot = simulation.ref.alloc %value {native.bytecode_owner_release} : i8 -> !simulation.ref<i8>
      %held = simulation.ref.load %slot : !simulation.ref<i8> -> i8
      simulation.ref.release_owner %slot {native.bytecode_owner_release} : !simulation.ref<i8>
      %picked = simulation.call @pick(%ctx, %held) : (!simulation.context, i8) -> i8
      simulation.ref.store %picked to %out : i8, !simulation.ref<i8>
      simulation.suspend.change %in to ^body : !simulation.ref<i8>
    }
  }
}

// LOCAL-LABEL: function pick
// LOCAL-NEXT: local allocation
// LOCAL-LABEL: function copy
// LOCAL-NEXT: local allocation

// REGION: regions @copy valid=1

// ENCODE: simulation.func @pick
// ENCODE-SAME: simulation.bytecode_read_only
// ENCODE: simulation.func @twice
// ENCODE-SAME: simulation.bytecode_read_only
