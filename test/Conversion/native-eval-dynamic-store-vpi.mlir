// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' | FileCheck %s
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' | FileCheck %s --check-prefix=READ
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.llvm.mlir
// RUN: FileCheck %s --check-prefix=LOWER < %t.llvm.mlir
// RUN: FileCheck %s --check-prefix=CLEAN < %t.llvm.mlir

// An always_comb (entry_kind 4) store through a dynamic index (`v[i] = 1`)
// to a guarded root. Under writable VPI the eval body runs natively: the
// clean clone runs only behind the owner guard, which refuses it while a
// put, force or release has left the root dirty, so no checkpoint is needed.
// Talos keeps an always_comb store's contribution
// (simulation.continuous_store) so that a release reestablishes it, as for a
// continuous assignment (IEEE 1800-2023 10.6.2: "Releasing a variable that
// is driven by a continuous assignment ... shall reestablish that
// assignment"). The clean clone therefore writes the selected bits of the
// retained contribution planes as well as the value.
// CHECK-LABEL: simulation.design @dynamic_store
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK: simulation.func private @comb.__talos_eval_body_0(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK-SAME: schedule.eval.role = #schedule.eval_role<eval_body>
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK: simulation.func private @comb.__talos_eval_body_0.__talos_clean(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK-SAME: schedule.native.clean_eval_body
// CHECK-NOT: schedule.eval.checkpoint_only

// Read-only VPI cannot write the root: the body itself, with no clean clone,
// keeps its direct certificate.
// READ-LABEL: simulation.design @dynamic_store
// READ-NOT: schedule.eval.checkpoint_only
// READ: simulation.func private @comb.__talos_eval_body_0(
// READ-NOT: schedule.eval.checkpoint_only
// READ-SAME: schedule.eval.role = #schedule.eval_role<eval_body>
// READ-NOT: schedule.eval.checkpoint_only
// READ-LABEL: simulation.design @language_force

// The canonical body keeps the runtime's continuous store.
// LOWER-LABEL: llvm.func @comb.__talos_eval_body_0(
// LOWER: llvm.call @talos_rt_v1_native_state_store_continuous_plane(
// The four-state clean clone writes all of `v = '0` to each retained plane,
// then read-modify-writes the bit `v[i] = 1` selects in the retained value,
// unknown and mask planes (setting the mask bit), and then in the value
// plane. Every plane merges under the same selection mask, which is zero for
// an unknown or out-of-range index, so such an index writes no bit.
// LOWER-LABEL: llvm.func @comb.__talos_eval_body_0.__talos_clean(
// LOWER: %[[WHOLE:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[WHOLE_PLANE:.*]] = llvm.load %[[WHOLE]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: llvm.store %{{.*}}, %[[WHOLE_PLANE]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.mlir.addressof @__talos_continuous_mask
// LOWER: llvm.mlir.addressof @__talos_continuous_unknown
// LOWER: %[[VALUES:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[VALUE_PLANE:.*]] = llvm.load %[[VALUES]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[OLD:.*]] = llvm.load %[[VALUE_PLANE]] {{.*}} : !llvm.ptr -> i8
// LOWER-NEXT: %[[INPUT:.*]] = llvm.zext %{{.*}} : i1 to i64
// LOWER-NEXT: %[[SHIFTED:.*]] = llvm.shl %[[INPUT]], %[[OFFSET:.*]] : i64
// LOWER-NEXT: %[[OLD_WORD:.*]] = llvm.zext %[[OLD]] : i8 to i64
// LOWER-NEXT: %[[DIFFERENT:.*]] = llvm.xor %[[OLD_WORD]], %[[SHIFTED]] : i64
// LOWER-NEXT: %[[CHANGED:.*]] = llvm.and %[[SELECTED:.*]], %[[DIFFERENT]] : i64
// LOWER-NEXT: %[[MERGED:.*]] = llvm.xor %[[OLD_WORD]], %[[CHANGED]] : i64
// LOWER-NEXT: %[[NARROW:.*]] = llvm.trunc %[[MERGED]] : i64 to i8
// LOWER-NEXT: llvm.store %[[NARROW]], %[[VALUE_PLANE]] {{.*}} : i8, !llvm.ptr
// LOWER: %[[UNKNOWNS:.*]] = llvm.mlir.addressof @__talos_continuous_unknown : !llvm.ptr
// LOWER-NEXT: %[[UNKNOWN_PLANE:.*]] = llvm.load %[[UNKNOWNS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: llvm.load %[[UNKNOWN_PLANE]] {{.*}} : !llvm.ptr -> i8
// LOWER-NEXT: llvm.zext %{{.*}} : i1 to i64
// LOWER-NEXT: llvm.shl %{{.*}}, %[[OFFSET]] : i64
// LOWER: llvm.and %[[SELECTED]], %{{.*}} : i64
// LOWER: llvm.store %{{.*}}, %[[UNKNOWN_PLANE]] {{.*}} : i8, !llvm.ptr
// LOWER: %[[DRIVEN:.*]] = llvm.mlir.constant(true) : i1
// LOWER-NEXT: %[[MASKS:.*]] = llvm.mlir.addressof @__talos_continuous_mask : !llvm.ptr
// LOWER-NEXT: %[[MASK_PLANE:.*]] = llvm.load %[[MASKS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: llvm.load %[[MASK_PLANE]] {{.*}} : !llvm.ptr -> i8
// LOWER-NEXT: %[[DRIVEN_WORD:.*]] = llvm.zext %[[DRIVEN]] : i1 to i64
// LOWER-NEXT: llvm.shl %[[DRIVEN_WORD]], %[[OFFSET]] : i64
// LOWER: llvm.and %[[SELECTED]], %{{.*}} : i64
// LOWER: llvm.store %{{.*}}, %[[MASK_PLANE]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.and %[[SELECTED]], %{{.*}} : i64
// LOWER: %[[STATE:.*]] = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
// LOWER-NEXT: llvm.store %{{.*}}, %[[STATE]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.return
// The two-state clone reuses the plane addresses its whole-root store loaded
// and read-modify-writes the selected bit of the retained value and mask.
// LOWER-LABEL: llvm.func @comb.__talos_eval_body_0.__talos_clean.__talos_two_state_0(
// LOWER: %[[VALUES2:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[VALUE_PLANE2:.*]] = llvm.load %[[VALUES2]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: llvm.store %{{.*}}, %[[VALUE_PLANE2]] {{.*}} : i8, !llvm.ptr
// LOWER: %[[MASKS2:.*]] = llvm.mlir.addressof @__talos_continuous_mask : !llvm.ptr
// LOWER-NEXT: %[[MASK_PLANE2:.*]] = llvm.load %[[MASKS2]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: llvm.store %{{.*}}, %[[MASK_PLANE2]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.load %[[VALUE_PLANE2]] {{.*}} : !llvm.ptr -> i8
// LOWER: llvm.and %[[SELECTED2:.*]], %{{.*}} : i64
// LOWER: llvm.store %{{.*}}, %[[VALUE_PLANE2]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.load %[[MASK_PLANE2]] {{.*}} : !llvm.ptr -> i8
// LOWER: llvm.and %[[SELECTED2]], %{{.*}} : i64
// LOWER: llvm.store %{{.*}}, %[[MASK_PLANE2]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.return

// No clean clone calls the runtime's state helpers.
// CLEAN-LABEL: llvm.func @comb.__talos_eval_body_0.__talos_clean(
// CLEAN-NOT: llvm.call @talos_rt_v1_
// CLEAN-LABEL: llvm.func @comb.__talos_eval_body_0.__talos_clean.__talos_two_state_0(
// CLEAN-NOT: llvm.call @talos_rt_v1_
// CLEAN: llvm.return

!bits = !simulation.packed_array<7 : 0 x !simulation.logic<1>>
!index = !simulation.logic<3>
!c = !simulation.context
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @dynamic_store {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.comb"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.stimulus"
    simulation.storage.decl 0 in 0 : !bits design hierarchy "top.v"
    simulation.storage.decl 1 in 0 : !index design hierarchy "top.i"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %v = simulation.context.storage %ctx[0] : !simulation.ref<!bits>
      %i = simulation.context.storage %ctx[1] : !simulation.ref<!index>
      %s = simulation.spawn @stimulus(%ctx, %i) : !c, !simulation.ref<!index> -> !simulation.process
      %p = simulation.spawn @comb(%ctx, %v, %i) : !c, !simulation.ref<!bits>, !simulation.ref<!index> -> !simulation.process
      simulation.return
    }
    // always_comb begin v = '0; v[i] = 1'b1; end
    simulation.func @comb(%ctx: !c {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %i: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %zero = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      %cleared = simulation.packed.unflatten %zero : (!simulation.logic<8>) -> !bits
      simulation.ref.store %cleared to %v {simulation.continuous_store} : !bits, !simulation.ref<!bits>
      %index = simulation.ref.load %i : !simulation.ref<!index> -> !index
      %wide = simulation.logic.resize %index signed = false : !index -> !simulation.logic<65>
      %bit = simulation.ref.array_element %v[%wide] : (!simulation.ref<!bits>, !simulation.logic<65>) -> !simulation.ref<!simulation.logic<1>>
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.ref.store %one to %bit {simulation.continuous_store} : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.suspend.change %i to ^body <{site = #schedule.continuation<id = 1>}> : !simulation.ref<!index>
    }
    simulation.func @stimulus(%ctx: !c {simulation.capture_kind = 0 : i32},
        %i: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %two = simulation.logic.constant 2 : i3, 0 : i3 : !index
      simulation.ref.store %two to %i : !index, !simulation.ref<!index>
      simulation.return
    }
  }
}

// -----

// A procedural force (IEEE 1800-2023 10.6.2) anywhere in the design leaves a
// guarded root without a direct certificate, so the same always_comb keeps
// its runtime checkpoint even though the force names another variable.
// CHECK-LABEL: simulation.design @language_force
// CHECK: simulation.func private @forced_comb.__talos_eval_body_0({{.*}}schedule.eval.checkpoint_only

!bits = !simulation.packed_array<7 : 0 x !simulation.logic<1>>
!index = !simulation.logic<3>
!c = !simulation.context
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @language_force {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.comb"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.stimulus"
    simulation.storage.decl 0 in 0 : !bits design hierarchy "top.v"
    simulation.storage.decl 1 in 0 : !index design hierarchy "top.i"
    simulation.storage.decl 2 in 0 : !simulation.logic<1> design hierarchy "top.f"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %v = simulation.context.storage %ctx[0] : !simulation.ref<!bits>
      %i = simulation.context.storage %ctx[1] : !simulation.ref<!index>
      %f = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<1>>
      %s = simulation.spawn @stimulus(%ctx, %i, %f) : !c, !simulation.ref<!index>, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %p = simulation.spawn @forced_comb(%ctx, %v, %i) : !c, !simulation.ref<!bits>, !simulation.ref<!index> -> !simulation.process
      simulation.return
    }
    simulation.func @forced_comb(%ctx: !c {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %i: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %zero = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      %cleared = simulation.packed.unflatten %zero : (!simulation.logic<8>) -> !bits
      simulation.ref.store %cleared to %v {simulation.continuous_store} : !bits, !simulation.ref<!bits>
      %index = simulation.ref.load %i : !simulation.ref<!index> -> !index
      %wide = simulation.logic.resize %index signed = false : !index -> !simulation.logic<65>
      %bit = simulation.ref.array_element %v[%wide] : (!simulation.ref<!bits>, !simulation.logic<65>) -> !simulation.ref<!simulation.logic<1>>
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.ref.store %one to %bit {simulation.continuous_store} : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.suspend.change %i to ^body <{site = #schedule.continuation<id = 1>}> : !simulation.ref<!index>
    }
    // i = 2; force f = 1'b1;
    simulation.func @stimulus(%ctx: !c {simulation.capture_kind = 0 : i32},
        %i: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %f: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %two = simulation.logic.constant 2 : i3, 0 : i3 : !index
      simulation.ref.store %two to %i : !index, !simulation.ref<!index>
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.override %f = %one assign false : !simulation.ref<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }
  }
}

// -----

// Three more continuous dynamic stores, each with its own clean clone.
// CHECK-LABEL: simulation.design @retained_windows
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK: simulation.func private @wide_comb.__talos_eval_body_0.__talos_clean(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK-SAME: schedule.native.clean_eval_body
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK: simulation.func private @bit_comb.__talos_eval_body_0.__talos_clean(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK-SAME: schedule.native.clean_eval_body
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK: simulation.func private @unit_comb.__talos_eval_body_0.__talos_clean(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK-SAME: schedule.native.clean_eval_body
// CHECK-NOT: schedule.eval.checkpoint_only

// `w[i +: 26]` of a 100-bit root writes through a window at the field's
// dynamic byte. The state value plane keeps its 64-bit native window, which
// the state planes' tail guard covers. The retained planes have no tail
// guard, so each takes the byte-exact window the field's bit offset in that
// byte needs: 32 bits for an offset up to 6 (32 - 26), otherwise 40.
// LOWER-LABEL: llvm.func @wide_comb.__talos_eval_body_0.__talos_clean(
// LOWER: %[[NARROW_LIMIT:.*]] = llvm.mlir.constant(6 : i64) : i64
// LOWER-NEXT: %[[NEEDS_WIDE:.*]] = llvm.icmp "ugt" %[[BIT:.*]], %[[NARROW_LIMIT]] : i64
// LOWER-NEXT: llvm.cond_br %[[NEEDS_WIDE]], ^[[WIDE:bb[0-9]+]], ^[[NARROW:bb[0-9]+]]
// LOWER-NEXT: ^[[NARROW]]:
// LOWER: %[[VALUES:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[VALUE_PLANE:.*]] = llvm.load %[[VALUES]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[VALUE_AT:.*]] = llvm.getelementptr %[[VALUE_PLANE]][%[[BYTE:.*]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[VALUE_AT]] {{.*}} : !llvm.ptr -> i32
// LOWER: llvm.store %{{.*}}, %[[VALUE_AT]] {{.*}} : i32, !llvm.ptr
// LOWER: ^[[WIDE]]:
// LOWER: %[[VALUES40:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[VALUE_PLANE40:.*]] = llvm.load %[[VALUES40]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[VALUE_AT40:.*]] = llvm.getelementptr %[[VALUE_PLANE40]][%[[BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[VALUE_AT40]] {{.*}} : !llvm.ptr -> i40
// LOWER: llvm.store %{{.*}}, %[[VALUE_AT40]] {{.*}} : i40, !llvm.ptr
// LOWER: %[[UNKNOWN_LIMIT:.*]] = llvm.mlir.constant(6 : i64) : i64
// LOWER-NEXT: llvm.icmp "ugt" %[[BIT]], %[[UNKNOWN_LIMIT]] : i64
// LOWER: %[[UNKNOWNS:.*]] = llvm.mlir.addressof @__talos_continuous_unknown : !llvm.ptr
// LOWER-NEXT: %[[UNKNOWN_PLANE:.*]] = llvm.load %[[UNKNOWNS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[UNKNOWN_AT:.*]] = llvm.getelementptr %[[UNKNOWN_PLANE]][%[[BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[UNKNOWN_AT]] {{.*}} : !llvm.ptr -> i32
// LOWER: llvm.store %{{.*}}, %[[UNKNOWN_AT]] {{.*}} : i32, !llvm.ptr
// LOWER: %[[UNKNOWNS40:.*]] = llvm.mlir.addressof @__talos_continuous_unknown : !llvm.ptr
// LOWER-NEXT: %[[UNKNOWN_PLANE40:.*]] = llvm.load %[[UNKNOWNS40]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[UNKNOWN_AT40:.*]] = llvm.getelementptr %[[UNKNOWN_PLANE40]][%[[BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[UNKNOWN_AT40]] {{.*}} : !llvm.ptr -> i40
// LOWER: llvm.store %{{.*}}, %[[UNKNOWN_AT40]] {{.*}} : i40, !llvm.ptr
// LOWER: %[[MASK_LIMIT:.*]] = llvm.mlir.constant(6 : i64) : i64
// LOWER-NEXT: llvm.icmp "ugt" %[[BIT]], %[[MASK_LIMIT]] : i64
// LOWER: %[[MASKS:.*]] = llvm.mlir.addressof @__talos_continuous_mask : !llvm.ptr
// LOWER-NEXT: %[[MASK_PLANE:.*]] = llvm.load %[[MASKS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[MASK_AT:.*]] = llvm.getelementptr %[[MASK_PLANE]][%[[BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[MASK_AT]] {{.*}} : !llvm.ptr -> i32
// LOWER: llvm.store %{{.*}}, %[[MASK_AT]] {{.*}} : i32, !llvm.ptr
// LOWER: %[[MASKS40:.*]] = llvm.mlir.addressof @__talos_continuous_mask : !llvm.ptr
// LOWER-NEXT: %[[MASK_PLANE40:.*]] = llvm.load %[[MASKS40]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[MASK_AT40:.*]] = llvm.getelementptr %[[MASK_PLANE40]][%[[BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[MASK_AT40]] {{.*}} : !llvm.ptr -> i40
// LOWER: llvm.store %{{.*}}, %[[MASK_AT40]] {{.*}} : i40, !llvm.ptr
// LOWER: %[[STATE:.*]] = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
// LOWER-NEXT: %[[STATE_AT:.*]] = llvm.getelementptr %[[STATE]][%[[BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.load %[[STATE_AT]] {{.*}} : !llvm.ptr -> i64
// LOWER: llvm.store %{{.*}}, %[[STATE_AT]] {{.*}} : i64, !llvm.ptr
// LOWER: llvm.return
// `b[j] = 1` to a 2-state `bit` root retains its value and mask; a bit has
// no X/Z, so its contribution has no unknown plane to write.
// LOWER-LABEL: llvm.func @bit_comb.__talos_eval_body_0.__talos_clean(
// LOWER: %[[BIT_VALUES:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[BIT_VALUE_BASE:.*]] = llvm.load %[[BIT_VALUES]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[BIT_VALUE_AT:.*]] = llvm.getelementptr %[[BIT_VALUE_BASE]]
// LOWER-NEXT: llvm.store %{{.*}}, %[[BIT_VALUE_AT]] {{.*}} : i8, !llvm.ptr
// LOWER: %[[BIT_MASKS:.*]] = llvm.mlir.addressof @__talos_continuous_mask : !llvm.ptr
// LOWER-NEXT: %[[BIT_MASK_BASE:.*]] = llvm.load %[[BIT_MASKS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[BIT_MASK_AT:.*]] = llvm.getelementptr %[[BIT_MASK_BASE]]
// LOWER-NEXT: llvm.store %{{.*}}, %[[BIT_MASK_AT]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.load %[[BIT_VALUE_AT]] {{.*}} : !llvm.ptr -> i8
// LOWER: llvm.and %[[BIT_SELECTED:.*]], %{{.*}} : i64
// LOWER: llvm.store %{{.*}}, %[[BIT_VALUE_AT]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.load %[[BIT_MASK_AT]] {{.*}} : !llvm.ptr -> i8
// LOWER: llvm.and %[[BIT_SELECTED]], %{{.*}} : i64
// LOWER: llvm.store %{{.*}}, %[[BIT_MASK_AT]] {{.*}} : i8, !llvm.ptr
// LOWER: llvm.return
// `m[j] = 8'h5a` stores a whole element of `logic [7:0] m [16]`, an 8-bit
// access unit at the element's dynamic byte. The unit owns the slot, so each
// retained plane takes the unit's width and the store does not read the old
// retained bytes first.
// LOWER-LABEL: llvm.func @unit_comb.__talos_eval_body_0.__talos_clean(
// LOWER-NOT: @__talos_continuous_
// LOWER: %[[UNIT_VALUES:.*]] = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
// LOWER-NEXT: %[[UNIT_VALUE_PLANE:.*]] = llvm.load %[[UNIT_VALUES]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[UNIT_VALUE_AT:.*]] = llvm.getelementptr %[[UNIT_VALUE_PLANE]][%[[UNIT_BYTE:.*]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.store %{{.*}}, %[[UNIT_VALUE_AT]] {{.*}} : i8, !llvm.ptr
// LOWER-NOT: @__talos_continuous_
// LOWER: %[[UNIT_UNKNOWNS:.*]] = llvm.mlir.addressof @__talos_continuous_unknown : !llvm.ptr
// LOWER-NEXT: %[[UNIT_UNKNOWN_PLANE:.*]] = llvm.load %[[UNIT_UNKNOWNS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[UNIT_UNKNOWN_AT:.*]] = llvm.getelementptr %[[UNIT_UNKNOWN_PLANE]][%[[UNIT_BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.store %{{.*}}, %[[UNIT_UNKNOWN_AT]] {{.*}} : i8, !llvm.ptr
// LOWER-NOT: @__talos_continuous_
// LOWER: %[[UNIT_MASKS:.*]] = llvm.mlir.addressof @__talos_continuous_mask : !llvm.ptr
// LOWER-NEXT: %[[UNIT_MASK_PLANE:.*]] = llvm.load %[[UNIT_MASKS]] {{.*}} : !llvm.ptr -> !llvm.ptr
// LOWER-NEXT: %[[UNIT_MASK_AT:.*]] = llvm.getelementptr %[[UNIT_MASK_PLANE]][%[[UNIT_BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.store %{{.*}}, %[[UNIT_MASK_AT]] {{.*}} : i8, !llvm.ptr
// LOWER: %[[UNIT_STATE:.*]] = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
// LOWER-NEXT: %[[UNIT_STATE_AT:.*]] = llvm.getelementptr %[[UNIT_STATE]][%[[UNIT_BYTE]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// LOWER-NEXT: llvm.store %{{.*}}, %[[UNIT_STATE_AT]] {{.*}} : i8, !llvm.ptr
// LOWER-LABEL: llvm.func @wide_comb.__talos_eval_body_0.__talos_clean.__talos_two_state_0(
// The range ends at the next function, so an early return cannot hide a
// later write.
// CLEAN-LABEL: llvm.func @bit_comb.__talos_eval_body_0.__talos_clean(
// CLEAN-NOT: @__talos_continuous_unknown
// CLEAN: llvm.func @

!wide = !simulation.logic<100>
!part = !simulation.logic<26>
!wideIndex = !simulation.logic<7>
!bits = !simulation.packed_array<7 : 0 x i1>
!index = !simulation.logic<3>
!memory = !simulation.unpacked_array<0 : 15 x !simulation.logic<8>>
!c = !simulation.context
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @retained_windows {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.wide_comb"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.bit_comb"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.stimulus"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "top.unit_comb"
    simulation.storage.decl 0 in 0 : !wide design hierarchy "top.w"
    simulation.storage.decl 1 in 0 : !wideIndex design hierarchy "top.i"
    simulation.storage.decl 2 in 0 : !bits design hierarchy "top.b"
    simulation.storage.decl 3 in 0 : !index design hierarchy "top.j"
    simulation.storage.decl 4 in 0 : !memory design hierarchy "top.m"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %w = simulation.context.storage %ctx[0] : !simulation.ref<!wide>
      %i = simulation.context.storage %ctx[1] : !simulation.ref<!wideIndex>
      %b = simulation.context.storage %ctx[2] : !simulation.ref<!bits>
      %j = simulation.context.storage %ctx[3] : !simulation.ref<!index>
      %m = simulation.context.storage %ctx[4] : !simulation.ref<!memory>
      %s = simulation.spawn @stimulus(%ctx, %i, %j) : !c, !simulation.ref<!wideIndex>, !simulation.ref<!index> -> !simulation.process
      %p = simulation.spawn @wide_comb(%ctx, %w, %i) : !c, !simulation.ref<!wide>, !simulation.ref<!wideIndex> -> !simulation.process
      %q = simulation.spawn @bit_comb(%ctx, %b, %j) : !c, !simulation.ref<!bits>, !simulation.ref<!index> -> !simulation.process
      %u = simulation.spawn @unit_comb(%ctx, %m, %j) : !c, !simulation.ref<!memory>, !simulation.ref<!index> -> !simulation.process
      simulation.return
    }
    // always_comb begin w = '0; w[i +: 26] = 26'h5; end
    simulation.func @wide_comb(%ctx: !c {simulation.capture_kind = 0 : i32},
        %w: !simulation.ref<!wide> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %i: !simulation.ref<!wideIndex> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %zero = simulation.logic.constant 0 : i100, 0 : i100 : !wide
      simulation.ref.store %zero to %w {simulation.continuous_store} : !wide, !simulation.ref<!wide>
      %index = simulation.ref.load %i : !simulation.ref<!wideIndex> -> !wideIndex
      %low = simulation.logic.resize %index signed = false : !wideIndex -> !simulation.logic<66>
      %field = simulation.ref.dyn_extract %w from %low : (!simulation.ref<!wide>, !simulation.logic<66>) -> !simulation.ref<!part>
      %five = simulation.logic.constant 5 : i26, 0 : i26 : !part
      simulation.ref.store %five to %field {simulation.continuous_store} : !part, !simulation.ref<!part>
      simulation.suspend.change %i to ^body <{site = #schedule.continuation<id = 1>}> : !simulation.ref<!wideIndex>
    }
    // always_comb begin b = '0; b[j] = 1'b1; end
    simulation.func @bit_comb(%ctx: !c {simulation.capture_kind = 0 : i32},
        %b: !simulation.ref<!bits> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %j: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %zero = arith.constant 0 : i8
      %cleared = simulation.packed.unflatten %zero : (i8) -> !bits
      simulation.ref.store %cleared to %b {simulation.continuous_store} : !bits, !simulation.ref<!bits>
      %index = simulation.ref.load %j : !simulation.ref<!index> -> !index
      %wide = simulation.logic.resize %index signed = false : !index -> !simulation.logic<65>
      %bit = simulation.ref.array_element %b[%wide] : (!simulation.ref<!bits>, !simulation.logic<65>) -> !simulation.ref<i1>
      %one = arith.constant true
      simulation.ref.store %one to %bit {simulation.continuous_store} : i1, !simulation.ref<i1>
      simulation.suspend.change %j to ^body <{site = #schedule.continuation<id = 2>}> : !simulation.ref<!index>
    }
    // always_comb m[j] = 8'h5a;
    simulation.func @unit_comb(%ctx: !c {simulation.capture_kind = 0 : i32},
        %m: !simulation.ref<!memory> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
        %j: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      cf.br ^body
    ^body:
      %index = simulation.ref.load %j : !simulation.ref<!index> -> !index
      %wide = simulation.logic.resize %index signed = false : !index -> !simulation.logic<65>
      %word = simulation.ref.array_element %m[%wide] : (!simulation.ref<!memory>, !simulation.logic<65>) -> !simulation.ref<!simulation.logic<8>>
      %value = simulation.logic.constant 90 : i8, 0 : i8 : !simulation.logic<8>
      simulation.ref.store %value to %word {simulation.continuous_store} : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.suspend.change %j to ^body <{site = #schedule.continuation<id = 3>}> : !simulation.ref<!index>
    }
    simulation.func @stimulus(%ctx: !c {simulation.capture_kind = 0 : i32},
        %i: !simulation.ref<!wideIndex> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %j: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %three = simulation.logic.constant 3 : i7, 0 : i7 : !wideIndex
      simulation.ref.store %three to %i : !wideIndex, !simulation.ref<!wideIndex>
      %two = simulation.logic.constant 2 : i3, 0 : i3 : !index
      simulation.ref.store %two to %j : !index, !simulation.ref<!index>
      simulation.return
    }
  }
}
