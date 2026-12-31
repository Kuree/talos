// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BC
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// A private copy can take the old references if the arrays compare equal
// (7.10.3). A borrowed array still needs a separate copy.
!packed = !simulation.packed_struct<[
  #simulation.field<name = "p", type = !simulation.packed_array<4 : 0 x i32>, ordinal = 0, packedOffset = 0>]>
!choice = !simulation.packed_union<fields = [
  #simulation.field<name = "v", type = !simulation.logic<96>, ordinal = 0, packedOffset = 0>], isTagged = false>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "p", type = !packed, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "u", type = !choice, ordinal = 1, packedOffset = 0>]>
!union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "n", type = i32, ordinal = 0, packedOffset = 0>], isTagged = false>
!q = !simulation.queue<!record, 0>
!d = !simulation.dynamic_array<!simulation.unpacked_array<0 : 1 x !union>>
!a = !simulation.assoc_array<i32, !simulation.logic<4>, true, false>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @copy {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.managed.null : !q
      %d = simulation.managed.null : !d
      %a = simulation.managed.null : !a
      %borrowed = simulation.container.clone %q, %q : (!q, !q) -> !q
      %queue = simulation.container.clone %borrowed, %q <{owned}> : (!q, !q) -> !q
      %dyn = simulation.container.clone %d, %d <{owned}> : (!d, !d) -> !d
      %assoc = simulation.container.clone %a, %a <{owned}> : (!a, !a) -> !a
      simulation.return
    }
  }
}

// BC: intrinsic {{.*}}id=0x00010435 inputs=2 outputs=1 flags=0
// BC: intrinsic {{.*}}id=0x00010435 inputs=2 outputs=1 flags=1
// CHECK: llvm.call @talos_rt_v1_container_clone_changed
// CHECK-COUNT-3: llvm.call @talos_rt_v1_container_assign_owned
