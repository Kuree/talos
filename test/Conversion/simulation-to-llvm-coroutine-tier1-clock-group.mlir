// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | FileCheck %s --implicit-check-not=schedule.eval.tier2_convergence
// RUN: talos-opt %s '--test-talos-set-module-attributes=attrs="{native.closed_executable}"' > %t.closed.mlir
// RUN: talos-opt %t.closed.mlir --convert-talos-sim-processes-to-llvm-coroutines -o %t.lowered.mlir
// RUN: FileCheck %s --check-prefix=REUSE --implicit-check-not='llvm.func @__talos_direct_fragment_1_1.__talos_execute.two_state(' < %t.lowered.mlir
// RUN: FileCheck %s --check-prefix=RETAIN < %t.lowered.mlir
// RUN: talos-opt %t.closed.mlir --mlir-disable-threading --convert-talos-sim-processes-to-llvm-coroutines -o %t.serial.mlir
// RUN: diff %t.lowered.mlir %t.serial.mlir
// RUN: talos-translate --mlir-to-llvmir %t.lowered.mlir | opt -passes=verify -disable-output

// This fixture is already at the coroutine-conversion boundary: its compute
// graph, static state plan, superstep, and three-tier schedule are explicit.
// The RUN line intentionally invokes exactly one pass.  Pin the steady-state
// shape of an ordinary synchronous clock group so it cannot silently regress
// from one Tier-1 evaluator to per-fragment or runtime scheduling.
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @tier1_clock_group <{compute_graph = #schedule.graph<version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @update, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 2, function = @update, block = 2, region = active, action = continue, tier = native, cost = 4, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 6, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 2, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 1, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 6, target = 5, kind = process_order>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>}> attributes {schedule.compute_kernels = [#schedule.kernel<id = 0, region = active, schedule = acyclic, lane = 0, cost = 1, loweringReady = true, fragments = [0]>, #schedule.kernel<id = 1, region = active, schedule = acyclic, lane = 0, cost = 1, loweringReady = true, fragments = [1]>, #schedule.kernel<id = 2, region = active, schedule = acyclic, lane = 0, cost = 9, loweringReady = true, fragments = [2, 3, 4, 5, 6]>], schedule.static_specialization = #schedule.static_specialization<version = 1, maxPackedWidth = 64, sourceGraph = <version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @update, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 2, function = @update, block = 2, region = active, action = continue, tier = native, cost = 4, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 6, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 2, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 1, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 6, target = 5, kind = process_order>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, roots = [#schedule.static_state_root<descriptor = 0, width = 1, direct = true, guarded = false, nba = false>, #schedule.static_state_root<descriptor = 1, width = 32, direct = true, guarded = false, nba = false>], actorRoots = [#schedule.static_actor_root<function = @clock, descriptor = 0, read = true, write = true>, #schedule.static_actor_root<function = @update, descriptor = 0, read = true, write = false>, #schedule.static_actor_root<function = @update, descriptor = 1, read = true, write = true>], nbaRoots = []>, schedule.static_superstep = #schedule.static_superstep<version = 1, sourceGraph = <version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @update, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 2, function = @update, block = 2, region = active, action = continue, tier = native, cost = 4, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 6, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 2, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 1, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 6, target = 5, kind = process_order>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, actors = [@root, @update, @clock]>, schedule.three_tier_schedule = #schedule.three_tier_schedule<version = 1, sourceGraph = <version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @update, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 2, function = @update, block = 2, region = active, action = continue, tier = native, cost = 4, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 1, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 6, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 2, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 1, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 6, target = 5, kind = process_order>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, ownerCount = 3, triggers = [#schedule.trigger_group<id = 0, key = <resource = storage, descriptor = 0, low = 0, width = 1, edge = change>>], kernels = [#schedule.scheduled_kernel<id = 0, owner = 1, readyBit = 0, tier = tier1, region = active, schedule = acyclic, shared = true, loweringReady = true, twoStateEligible = true, promotionRoots = [], fragments = [0]>, #schedule.scheduled_kernel<id = 1, owner = 0, readyBit = 0, tier = tier1, region = active, schedule = acyclic, shared = false, loweringReady = true, twoStateEligible = true, promotionRoots = [#schedule.inductive_root<resource = storage, descriptor = 0>], fragments = [1]>, #schedule.scheduled_kernel<id = 2, owner = 2, readyBit = 0, tier = tier1, region = active, schedule = acyclic, shared = true, loweringReady = true, twoStateEligible = true, promotionRoots = [#schedule.inductive_root<resource = storage, descriptor = 0>, #schedule.inductive_root<resource = storage, descriptor = 1>], fragments = [2, 3, 4, 5, 6]>], roots = [#schedule.scheduled_root<resource = storage, descriptor = 0, low = 0, width = 1, owner = 2, tier = tier1>, #schedule.scheduled_root<resource = storage, descriptor = 1, low = 0, width = 32, owner = 2, tier = tier1>], ingress = [#schedule.scheduler_ingress<trigger = 0, owner = 0, readyBit = 0, fragment = 1>]>} {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "tier1_clock_group.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "tier1_clock_group.update"
    simulation.code_unit.decl 3 in 0 always hierarchy "tier1_clock_group.clock"
    simulation.code_unit.decl 4 in 0 function hierarchy "tier1_clock_group.update.__talos_eval_body_0" debug "generated native eval body" <{internal}>
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<32> design
    simulation.func @root(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, domain = 0 : i32, entry_kind = 0 : i32, home_region = 2 : i32}> {
      %0 = simulation.context.storage %arg0[0] : !simulation.ref<!simulation.logic<1>>
      %1 = simulation.context.storage %arg0[1] : !simulation.ref<!simulation.logic<32>>
      %2 = simulation.spawn @update(%arg0, %0, %1) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<32>> -> !simulation.process
      %3 = simulation.spawn @clock(%arg0, %0) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }
    simulation.func @update(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !simulation.ref<!simulation.logic<32>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 3 : i32, home_region = 2 : i32}> attributes {schedule.eval.body = @update.__talos_eval_body_0, schedule.native.region_body} {
      cf.br ^bb1
    ^bb1:  // 2 preds: ^bb0, ^bb2
      simulation.suspend.change %arg1 to ^bb2 <{site = #schedule.continuation<id = 1>}> : !simulation.ref<!simulation.logic<1>>
    ^bb2:  // pred: ^bb1
      %0 = simulation.ref.load %arg2 : !simulation.ref<!simulation.logic<32>> -> !simulation.logic<32>
      %1 = simulation.logic.unary bit_not %0 : (!simulation.logic<32>) -> !simulation.logic<32>
      simulation.ref.store %1 to %arg2 : !simulation.logic<32>, !simulation.ref<!simulation.logic<32>>
      cf.br ^bb1
    }
    simulation.func private @update.__talos_eval_body_0(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !simulation.ref<!simulation.logic<32>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 4 : i64, domain = 0 : i32, entry_kind = 8 : i32, home_region = 2 : i32}> attributes {schedule.eval.borrowed_captures, schedule.eval.continuation = 1 : i32, schedule.eval.raw_captures, schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 2 : i64, continuation = 1 : i32>]} {
      %0 = simulation.ref.load %arg2 : !simulation.ref<!simulation.logic<32>> -> !simulation.logic<32>
      %1 = simulation.logic.unary bit_not %0 : (!simulation.logic<32>) -> !simulation.logic<32>
      simulation.ref.store %1 to %arg2 : !simulation.logic<32>, !simulation.ref<!simulation.logic<32>>
      simulation.return
    }
    simulation.func @clock(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 3 : i64, domain = 0 : i32, entry_kind = 3 : i32, home_region = 2 : i32}> {
      cf.br ^bb1
    ^bb1:  // 2 preds: ^bb0, ^bb2
      %0 = simulation.time.constant 1
      simulation.suspend.delay %0 to ^bb2 <{site = #schedule.continuation<id = 2>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^bb2:  // pred: ^bb1
      %1 = simulation.ref.load %arg1 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %2 = simulation.logic.unary bit_not %1 : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %2 to %arg1 : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      cf.br ^bb1
    }
  }
  // IEEE 1800-2023 6.3.1: a proven caller cannot strengthen other entries.
  llvm.func @mixed_wrapper(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.two_state_wrapper} {
    %ok = llvm.mlir.constant(0 : i32) : i32
    llvm.return %ok : i32
  }
  llvm.func @address_wrapper(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.two_state_wrapper} {
    %ok = llvm.mlir.constant(0 : i32) : i32
    llvm.return %ok : i32
  }
  llvm.func @wrapper_users(%ctx: !llvm.ptr) -> !llvm.ptr {
    %a = llvm.call @mixed_wrapper(%ctx) {schedule.eval.proven_two_state_call} : (!llvm.ptr) -> i32
    %b = llvm.call @mixed_wrapper(%ctx) : (!llvm.ptr) -> i32
    %c = llvm.call @address_wrapper(%ctx) {schedule.eval.proven_two_state_call} : (!llvm.ptr) -> i32
    %address = llvm.mlir.addressof @address_wrapper : !llvm.ptr
    llvm.return %address : !llvm.ptr
  }
}

// RETAIN-LABEL: llvm.func @mixed_wrapper(
// RETAIN-SAME: attributes {schedule.eval.two_state_wrapper}
// RETAIN-LABEL: llvm.func @address_wrapper(
// RETAIN-SAME: attributes {schedule.eval.two_state_wrapper}
// RETAIN-LABEL: llvm.func @wrapper_users(
// RETAIN: llvm.call @mixed_wrapper.__talos_trusted(
// RETAIN: llvm.call @mixed_wrapper(
// RETAIN: llvm.call @address_wrapper.__talos_trusted(
// RETAIN: llvm.mlir.addressof @address_wrapper
// REUSE-LABEL: llvm.func @__talos_direct_fragment_1_1.__talos_execute.two_state.__talos_trusted(
// REUSE-SAME: schedule.eval.trusted_two_state_closure
// REUSE-NOT: llvm.load
// REUSE: llvm.call @update.__talos_eval_body_0.__talos_two_state_0
// REUSE: llvm.return

// The plan exposes the coordinator's yield word (field 41) to the
// runtime scheduler.
// CHECK-LABEL: llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1()
// CHECK: %[[PLAN_YIELD:.+]] = llvm.mlir.addressof @__talos_eval_runtime_yield_v1
// CHECK-NEXT: %[[PLAN:.+]] = llvm.insertvalue %[[PLAN_YIELD]], %{{.+}}[41]
// CHECK-NEXT: %[[PLAN_HAND_OVER:.+]] = llvm.mlir.zero : !llvm.ptr
// CHECK-NEXT: %[[MOST:.+]] = llvm.insertvalue %[[PLAN_HAND_OVER]], %[[PLAN]][42]
// CHECK-NEXT: %[[PLAN_COMPLETE:.+]] = llvm.mlir.zero : !llvm.ptr
// CHECK-NEXT: %[[NEARLY:.+]] = llvm.insertvalue %[[PLAN_COMPLETE]], %[[MOST]][43]
// CHECK-NEXT: %[[PLAN_QUEUED:.+]] = llvm.mlir.zero : !llvm.ptr
// CHECK-NEXT: %[[WHOLE_PLAN:.+]] = llvm.insertvalue %[[PLAN_QUEUED]], %[[NEARLY]][44]
// CHECK-NEXT: llvm.return %[[WHOLE_PLAN]]
// CHECK: llvm.mlir.global internal @__talos_eval_runtime_yield_v1(0 : i32)

// One clock-sensitive activation owns the group. The shared dispatcher
// selects either value-domain executor without entering the runtime.
// CHECK-LABEL: llvm.func @__talos_direct_fragment_1_1.__talos_execute(
// CHECK-SAME: attributes {passthrough = ["alwaysinline"], schedule.eval.infallible}
// CHECK-LABEL: llvm.func @__talos_direct_fragment_1_1.__talos_execute.two_state(
// CHECK-SAME: attributes {passthrough = ["alwaysinline"], schedule.eval.infallible, schedule.eval.two_state_wrapper}
// At the NBA cut a generated driver (yield word COMMIT, 0) commits at once. A
// runtime scheduler call passes one cut without asking (FIRST_CUT, 3, then
// ALLOWED, 1) or asks whether runtime work below the Observed region (3:
// Active, Inactive and the runtime's own NBA events) remains; if so it keeps
// this call's four-state evidence, stores STAGED (2) and returns OK without
// committing (IEEE 1800-2023 4.4.2.4, 4.5).
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK-NEXT: %[[PENDING:.+]] = llvm.mlir.addressof @__talos_eval_promotion_pending_mask_v1
// CHECK-NOT: llvm.call @talos_rt_
// The cold call that counts very many rounds is the only one.
// CHECK: llvm.call @talos_rt_v1_scheduler_count_generated_runs
// CHECK-NOT: llvm.call @talos_rt_
// CHECK: %[[YIELD:.+]] = llvm.mlir.addressof @__talos_eval_runtime_yield_v1
// CHECK: %[[WORD:.+]] = llvm.load %[[YIELD]]
// CHECK: %[[COMMIT_WORD:.+]] = llvm.mlir.constant(0 : i32)
// CHECK: %[[GENERATED:.+]] = llvm.icmp "eq" %[[WORD]], %[[COMMIT_WORD]]
// CHECK: llvm.cond_br %[[GENERATED]], ^[[COMMIT:[^,]+]], ^[[DRIVEN:[^ ]+]]{{$}}
// CHECK-NOT: llvm.call @talos_rt_
// CHECK: llvm.load %[[PENDING]]
// CHECK: llvm.call @__talos_direct_fragment_1_1.__talos_execute(
// The proven call's trivial trusted wrapper is inlined: the dispatcher calls
// the selected two-state body directly.
// CHECK: llvm.call @update.__talos_eval_body_0.__talos_two_state_0(%arg1) {schedule.eval.direct_call}
// CHECK-NOT: llvm.call @talos_rt_
// CHECK: ^[[COMMIT]]:
// CHECK-NOT: llvm.call @talos_rt_
// CHECK: ^[[DRIVEN]]:
// CHECK: %[[FIRST:.+]] = llvm.mlir.constant(3 : i32)
// CHECK: %[[IS_FIRST:.+]] = llvm.icmp "eq" %[[WORD]], %[[FIRST]]
// CHECK: llvm.cond_br %[[IS_FIRST]], ^[[FIRST_CUT:[^,]+]], ^[[ASK:[^ ]+]]{{$}}
// CHECK: ^[[FIRST_CUT]]:
// CHECK: %[[ALLOWED:.+]] = llvm.mlir.constant(1 : i32)
// CHECK: llvm.store %[[ALLOWED]], %[[YIELD]]
// CHECK: llvm.br ^[[COMMIT]]{{$}}
// CHECK: ^[[ASK]]:
// CHECK: %[[OBSERVED:.+]] = llvm.mlir.constant(3 : i32)
// CHECK: %[[PENDING:.+]] = llvm.call @talos_rt_v1_scheduler_runtime_work_pending(%arg1, %[[OBSERVED]])
// CHECK: %[[YIELD_NOW:.+]] = llvm.icmp "ne" %[[PENDING]]
// CHECK: llvm.cond_br %[[YIELD_NOW]], ^[[YIELDED:[^,]+]], ^[[COMMIT]]{{$}}
// CHECK: ^[[YIELDED]]:
// CHECK: %[[STEP:.+]] = llvm.mlir.addressof @__talos_eval_step_four_state_fallback_v1
// CHECK: %[[KEPT:.+]] = llvm.or
// CHECK: llvm.store %[[KEPT]], %[[STEP]]
// CHECK: %[[STAGED:.+]] = llvm.mlir.constant(2 : i32)
// CHECK: llvm.store %[[STAGED]], %[[YIELD]]
// CHECK: %[[OK:.+]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: llvm.br ^{{.+}}(%[[OK]] : i32)
// The selected call carries the owner proof; no enclosing controller variant
// is required to preserve a direct two-state computation edge.
// CHECK-LABEL: llvm.func @__talos_direct_fragment_1_1.__talos_execute.two_state.__talos_trusted(
// CHECK-SAME: schedule.eval.trusted_two_state_closure
// CHECK-NOT: llvm.call %
// CHECK: llvm.call @update.__talos_eval_body_0.__talos_two_state_0
// CHECK: llvm.return
