// RUN: talos-opt %s --address-native-state-through-bases | FileCheck %s --implicit-check-not=native.state_bases_per_iteration
// RUN: talos-opt %s --address-native-state-through-bases | talos-translate --mlir-to-llvmir | %llvm_dist/bin/opt -S -passes='default<O3>' | FileCheck %s --check-prefix=O3

// A loop that dispatches to one of many cases per iteration marks the switch
// that starts each iteration. The state accesses that switch dominates use a
// laundered copy of each entry base made right before it, so the optimizer
// keeps their constant-offset addresses inside the iteration instead of
// computing all of them ahead of the loop. Accesses outside the iteration keep
// the entry bases, and the pass consumes the mark.

// CHECK-LABEL: llvm.func @drain(
// CHECK: %[[VALUE:.*]] = llvm.load %{{.*}} invariant dereferenceable<bytes = 4096>
// CHECK: %[[UNKNOWN:.*]] = llvm.load %{{.*}} invariant dereferenceable<bytes = 4096>
// CHECK: llvm.cond_br %{{.*}}, ^[[DISPATCH:bb[0-9]+]], ^[[DONE:bb[0-9]+]]
// CHECK: ^[[DISPATCH]]:
// CHECK: %[[SITE:.*]] = llvm.load %{{.*}} : !llvm.ptr -> i64
// CHECK-NEXT: %[[VALUE_IT:.*]] = llvm.intr.launder.invariant.group %[[VALUE]] : !llvm.ptr
// CHECK-NEXT: %[[UNKNOWN_IT:.*]] = llvm.intr.launder.invariant.group %[[UNKNOWN]] : !llvm.ptr
// CHECK-NEXT: llvm.switch %[[SITE]] : i64, ^{{bb[0-9]+}} [
// CHECK-NEXT: 0: ^[[FIRST:bb[0-9]+]],
// CHECK-NEXT: 1: ^[[SECOND:bb[0-9]+]]
// CHECK-NEXT: ]{{$}}
// CHECK: ^[[FIRST]]:
// CHECK-NEXT: llvm.getelementptr inbounds %[[VALUE_IT]][1001]
// CHECK: llvm.getelementptr inbounds %[[UNKNOWN_IT]][1001]
// CHECK: ^[[SECOND]]:
// CHECK-NEXT: llvm.getelementptr inbounds %[[VALUE_IT]][2003]
// CHECK: ^[[DONE]]:
// CHECK-NEXT: llvm.getelementptr inbounds %[[VALUE]][3005]

// After O3 the loop header still derives the base for each iteration, and the
// case address comes from that copy.
// O3-LABEL: define {{.*}}i32 @drain(
// O3: [[VALUE:%.*]] = load ptr, ptr @__talos_state_value_base
// O3: phi i32
// O3: [[VALUE_IT:%.*]] = tail call ptr @llvm.launder.invariant.group.p0(ptr nonnull [[VALUE]])
// O3-NEXT: tail call ptr @llvm.launder.invariant.group.p0(
// O3-NEXT: switch i64
// O3: getelementptr inbounds nuw i8, ptr [[VALUE_IT]], i64 1001
// O3: getelementptr inbounds nuw i8, ptr [[VALUE]], i64 3005
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<4096xi8>) {addr_space = 0 : i32} : !llvm.array<4096 x i8>
  llvm.mlir.global internal @__talos_state_unknown(dense<0> : tensor<4096xi8>) {addr_space = 0 : i32} : !llvm.array<4096 x i8>

  llvm.func @drain(%records: !llvm.ptr, %count: i32) -> i32 {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %one = llvm.mlir.constant(1 : i32) : i32
    %set = llvm.mlir.constant(1 : i8) : i8
    %clear = llvm.mlir.constant(0 : i8) : i8
    llvm.br ^head(%zero : i32)
  ^head(%index: i32):
    %more = llvm.icmp "ult" %index, %count : i32
    llvm.cond_br %more, ^dispatch, ^done
  ^dispatch:
    %slot = llvm.getelementptr %records[%index] : (!llvm.ptr, i32) -> !llvm.ptr, i64
    %site = llvm.load %slot : !llvm.ptr -> i64
    llvm.switch %site : i64, ^invalid [
      0: ^first,
      1: ^second
    ] {native.state_bases_per_iteration}
  ^first:
    %v0 = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %a0 = llvm.getelementptr inbounds %v0[1001] : (!llvm.ptr) -> !llvm.ptr, i8
    llvm.store %set, %a0 : i8, !llvm.ptr
    %u0 = llvm.mlir.addressof @__talos_state_unknown : !llvm.ptr
    %x0 = llvm.getelementptr inbounds %u0[1001] : (!llvm.ptr) -> !llvm.ptr, i8
    llvm.store %clear, %x0 : i8, !llvm.ptr
    llvm.br ^advance
  ^second:
    %v1 = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %a1 = llvm.getelementptr inbounds %v1[2003] : (!llvm.ptr) -> !llvm.ptr, i8
    llvm.store %set, %a1 : i8, !llvm.ptr
    llvm.br ^advance
  ^advance:
    %next = llvm.add %index, %one : i32
    llvm.br ^head(%next : i32)
  ^invalid:
    llvm.return %one : i32
  ^done:
    %v2 = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %a2 = llvm.getelementptr inbounds %v2[3005] : (!llvm.ptr) -> !llvm.ptr, i8
    llvm.store %set, %a2 : i8, !llvm.ptr
    llvm.return %zero : i32
  }
}
