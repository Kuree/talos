// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   > %t
// RUN: FileCheck %s < %t
// RUN: FileCheck %s --check-prefix=NO-PURE-CLONE < %t
// RUN: FileCheck %s --check-prefix=NO-UNSAFE-TWO-STATE < %t
// RUN: talos-opt %s '--test-talos-set-module-attributes=attrs="{native.disable_two_state_specialization}"' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=FOUR --implicit-check-not='__talos_two_state' --implicit-check-not='schedule.eval.local_promotion_ranges' --implicit-check-not='schedule.eval.discardable_store'

// This preplanned body has no NBA operation, so its shared helper transition
// is independent of the inert static-NBA metadata. The one conversion pass
// must rewrite transitions in the complete Eval call closure, not just in the
// directly tagged body, and retain the Tier-1 coordinator.
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @eval_wide_dynamic_nba <{compute_graph = #schedule.graph<version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 2, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 2, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 7, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 5, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @update, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 6, function = @update, block = 2, region = active, action = continue, tier = native, cost = 8, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 64, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>]>, #schedule.nba_commit<id = 7, slots = [], accumulatorSites = [0], frontierSites = [], effect = <effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = false, deferred = false, trigger = none>>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 2, target = 5, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 5, kind = process_order>, #schedule.edge<source = 6, target = 7, kind = nba_stage, resource = <effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = [#schedule.group<fragments = [7], schedule = acyclic, feedback = []>]>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>}> attributes {schedule.compute_kernels = [#schedule.kernel<id = 0, region = active, schedule = acyclic, lane = 0, cost = 22, loweringReady = true, fragments = [0, 2, 1, 3, 4, 6]>, #schedule.kernel<id = 1, region = active, schedule = acyclic, lane = 0, cost = 1, loweringReady = true, fragments = [5]>, #schedule.kernel<id = 2, region = nba, schedule = acyclic, lane = 0, cost = 1, loweringReady = true, fragments = [7]>], schedule.static_specialization = #schedule.static_specialization<version = 1, maxPackedWidth = 64, sourceGraph = <version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 2, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 2, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 7, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 5, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @update, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 6, function = @update, block = 2, region = active, action = continue, tier = native, cost = 8, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 64, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>]>, #schedule.nba_commit<id = 7, slots = [], accumulatorSites = [0], frontierSites = [], effect = <effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = false, deferred = false, trigger = none>>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 2, target = 5, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 5, kind = process_order>, #schedule.edge<source = 6, target = 7, kind = nba_stage, resource = <effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = [#schedule.group<fragments = [7], schedule = acyclic, feedback = []>]>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, roots = [#schedule.static_state_root<descriptor = 0, width = 1, direct = true, guarded = false, nba = false>, #schedule.static_state_root<descriptor = 1, width = 1024, direct = true, guarded = false, nba = true>, #schedule.static_state_root<descriptor = 2, width = 64, direct = true, guarded = false, nba = false>], actorRoots = [#schedule.static_actor_root<function = @clock, descriptor = 0, read = true, write = true>, #schedule.static_actor_root<function = @update, descriptor = 0, read = true, write = false>, #schedule.static_actor_root<function = @update, descriptor = 2, read = true, write = false>], nbaRoots = [1]>, schedule.static_superstep = #schedule.static_superstep<version = 1, sourceGraph = <version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 2, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 2, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 7, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 5, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @update, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 6, function = @update, block = 2, region = active, action = continue, tier = native, cost = 8, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 64, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>]>, #schedule.nba_commit<id = 7, slots = [], accumulatorSites = [0], frontierSites = [], effect = <effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = false, deferred = false, trigger = none>>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 2, target = 5, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 5, kind = process_order>, #schedule.edge<source = 6, target = 7, kind = nba_stage, resource = <effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = [#schedule.group<fragments = [7], schedule = acyclic, feedback = []>]>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, actors = [@root, @clock, @update]>, schedule.three_tier_schedule = #schedule.three_tier_schedule<version = 1, sourceGraph = <version = 1, vpi = off, workers = 1, nodes = [#schedule.fragment<id = 0, function = @clock, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 1, function = @clock, block = 1, region = active, action = suspend_delay, tier = native, cost = 2, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 2, function = @clock, block = 2, region = active, action = continue, tier = native, cost = 7, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]>, #schedule.fragment<id = 3, function = @root, block = 0, region = active, action = terminate, tier = native, cost = 5, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 4, function = @update, block = 0, region = active, action = continue, tier = native, cost = 0, lane = 0, twoState = true, effects = []>, #schedule.fragment<id = 5, function = @update, block = 1, region = active, action = suspend_change, tier = native, cost = 1, lane = 0, twoState = true, effects = [#schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>]>, #schedule.fragment<id = 6, function = @update, block = 2, region = active, action = continue, tier = native, cost = 8, lane = 0, twoState = true, effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 64, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>]>, #schedule.nba_commit<id = 7, slots = [], accumulatorSites = [0], frontierSites = [], effect = <effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = false, deferred = false, trigger = none>>], edges = [#schedule.edge<source = 0, target = 1, kind = process_order>, #schedule.edge<source = 1, target = 2, kind = resume>, #schedule.edge<source = 2, target = 1, kind = process_order>, #schedule.edge<source = 2, target = 5, kind = sensitivity, resource = <effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>>, #schedule.edge<source = 3, target = 0, kind = spawn>, #schedule.edge<source = 3, target = 4, kind = spawn>, #schedule.edge<source = 4, target = 5, kind = process_order>, #schedule.edge<source = 5, target = 6, kind = resume>, #schedule.edge<source = 6, target = 5, kind = process_order>, #schedule.edge<source = 6, target = 7, kind = nba_stage, resource = <effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>>], regions = [#schedule.region<kind = active, groups = [#schedule.group<fragments = [0], schedule = acyclic, feedback = []>, #schedule.group<fragments = [2], schedule = acyclic, feedback = []>, #schedule.group<fragments = [1], schedule = acyclic, feedback = []>, #schedule.group<fragments = [3], schedule = acyclic, feedback = []>, #schedule.group<fragments = [4], schedule = acyclic, feedback = []>, #schedule.group<fragments = [6], schedule = acyclic, feedback = []>, #schedule.group<fragments = [5], schedule = acyclic, feedback = []>]>, #schedule.region<kind = nba, groups = [#schedule.group<fragments = [7], schedule = acyclic, feedback = []>]>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>, ownerCount = 3, triggers = [#schedule.trigger_group<id = 0, key = <resource = storage, descriptor = 0, low = 0, width = 1, edge = change>>], kernels = [#schedule.scheduled_kernel<id = 0, owner = 1, readyBit = 0, tier = tier1, region = active, schedule = acyclic, shared = true, loweringReady = true, twoStateEligible = true, promotionRoots = [#schedule.inductive_root<resource = storage, descriptor = 0>, #schedule.inductive_root<resource = storage, descriptor = 2>], fragments = [0, 2, 1, 3, 4, 6]>, #schedule.scheduled_kernel<id = 1, owner = 0, readyBit = 0, tier = tier1, region = active, schedule = acyclic, shared = false, loweringReady = true, twoStateEligible = true, promotionRoots = [#schedule.inductive_root<resource = storage, descriptor = 0>], fragments = [5]>, #schedule.scheduled_kernel<id = 2, owner = 2, readyBit = 0, tier = tier1, region = nba, schedule = acyclic, shared = true, loweringReady = true, twoStateEligible = false, promotionRoots = [], fragments = [7]>], roots = [#schedule.scheduled_root<resource = storage, descriptor = 0, low = 0, width = 1, owner = 1, tier = tier1>, #schedule.scheduled_root<resource = storage, descriptor = 1, low = 0, width = 1024, owner = 2, tier = tier1>], ingress = [#schedule.scheduler_ingress<trigger = 0, owner = 0, readyBit = 0, fragment = 5>]>} {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "eval_wide_dynamic_nba.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "eval_wide_dynamic_nba.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "eval_wide_dynamic_nba.update"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design <{observability = 0 : i32}>
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 31 x !simulation.logic<32>> design <{observability = 0 : i32}>
    simulation.storage.decl 2 in 0 : !simulation.logic<64> design <{observability = 0 : i32}>
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 1 : !simulation.logic<1> design
    simulation.func @root(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 0 : i32, fragment_abi = #schedule.fragment_abi<version = 1, fragments = [3]>, home_region = 2 : i32}> {
      %0 = simulation.context.storage %arg0[0] : !simulation.ref<!simulation.logic<1>>
      %1 = simulation.context.storage %arg0[1] : !simulation.ref<!simulation.unpacked_array<0 : 31 x !simulation.logic<32>>>
      %2 = simulation.context.storage %arg0[2] : !simulation.ref<!simulation.logic<64>>
      %3 = simulation.spawn @clock(%arg0, %0) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %4 = simulation.spawn @update(%arg0, %0, %1, %2) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.unpacked_array<0 : 31 x !simulation.logic<32>>>, !simulation.ref<!simulation.logic<64>> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, domain = 0 : i32, effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>], entry_kind = 3 : i32, fragment_abi = #schedule.fragment_abi<version = 1, fragments = [0, 1, 2]>, home_region = 2 : i32}> {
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
    simulation.func @update(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !simulation.ref<!simulation.unpacked_array<0 : 31 x !simulation.logic<32>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %arg3: !simulation.ref<!simulation.logic<64>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 3 : i64, domain = 0 : i32, effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 64, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = watch, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = change>, #schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1024, dynamic = true, deferred = false, trigger = none>], entry_kind = 3 : i32, fragment_abi = #schedule.fragment_abi<version = 1, fragments = [4, 5, 6]>, home_region = 2 : i32}> attributes {schedule.eval.body = @update.__talos_eval_body_0} {
      cf.br ^bb1
    ^bb1:  // 2 preds: ^bb0, ^bb2
      simulation.suspend.change %arg1 to ^bb2 <{site = #schedule.continuation<id = 6>}> : !simulation.ref<!simulation.logic<1>>
    ^bb2:  // pred: ^bb1
      simulation.call @touch_clock(%arg0) : (!simulation.context) -> ()
      simulation.call @touch_net(%arg0) : (!simulation.context) -> ()
      simulation.call @touch_driver(%arg0) : (!simulation.context) -> ()
      %0 = simulation.ref.load %arg3 : !simulation.ref<!simulation.logic<64>> -> !simulation.logic<64>
      %1 = simulation.ref.array_element %arg2[%0] : (!simulation.ref<!simulation.unpacked_array<0 : 31 x !simulation.logic<32>>>, !simulation.logic<64>) -> !simulation.ref<!simulation.logic<32>>
      %2 = simulation.logic.constant -1515870811 : i32, 0 : i32 : !simulation.logic<32>
      cf.br ^bb1
    }
    simulation.code_unit.decl 4 in 0 function hierarchy "update.__talos_eval_body_0" debug "generated native eval body" <{internal}>
    simulation.func private @update.__talos_eval_body_0(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %arg2: !simulation.ref<!simulation.unpacked_array<0 : 31 x !simulation.logic<32>>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %arg3: !simulation.ref<!simulation.logic<64>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 4 : i64, domain = 0 : i32, entry_kind = 8 : i32, home_region = 2 : i32}> attributes {schedule.eval.borrowed_captures, schedule.eval.continuation = 6 : i32, schedule.eval.raw_captures, schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 3 : i64, continuation = 6 : i32>]} {
      cf.br ^bb1
    ^bb1:  // pred: ^bb0
      simulation.call @touch_clock(%arg0) : (!simulation.context) -> ()
      simulation.call @touch_net(%arg0) : (!simulation.context) -> ()
      simulation.call @touch_driver(%arg0) : (!simulation.context) -> ()
      %0 = simulation.ref.load %arg3 : !simulation.ref<!simulation.logic<64>> -> !simulation.logic<64>
      %1 = simulation.ref.array_element %arg2[%0] : (!simulation.ref<!simulation.unpacked_array<0 : 31 x !simulation.logic<32>>>, !simulation.logic<64>) -> !simulation.ref<!simulation.logic<32>>
      %2 = simulation.logic.constant -1515870811 : i32, 0 : i32 : !simulation.logic<32>
      simulation.return
    }
    simulation.code_unit.decl 5 in 0 function hierarchy "eval_wide_dynamic_nba.touch_clock" <{internal}>
    simulation.func private @touch_clock(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, domain = 0 : i32, effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>], entry_kind = 8 : i32, home_region = 2 : i32}> {
      simulation.call @pure_leaf(%arg0) : (!simulation.context) -> ()
      %clock = simulation.context.storage %arg0[0] : !simulation.ref<!simulation.logic<1>>
      // This is the exact post-promotion shape: the proven dominating value
      // has already replaced every load, while canonical publication remains.
      %value = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.ref.store %value to %clock {schedule.eval.discardable_store} : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return
    }
    simulation.code_unit.decl 6 in 0 function hierarchy "eval_wide_dynamic_nba.touch_net" <{internal}>
    simulation.func private @touch_net(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 6 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 8 : i32, home_region = 2 : i32}> {
      %net = simulation.context.net %arg0[0] : !simulation.net<!simulation.logic<1>>
      %value = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.net.write %net = %value : !simulation.net<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }
    simulation.code_unit.decl 7 in 0 function hierarchy "eval_wide_dynamic_nba.touch_driver" <{internal}>
    simulation.func private @touch_driver(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 7 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 8 : i32, home_region = 2 : i32}> {
      %driver = simulation.context.driver %arg0[0] : !simulation.driver<!simulation.logic<1>>
      %value = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.driver.drive %driver = %value : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }
    simulation.code_unit.decl 8 in 0 function hierarchy "eval_wide_dynamic_nba.pure_leaf" <{internal}>
    simulation.func private @pure_leaf(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 8 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 8 : i32, home_region = 2 : i32}> {
      simulation.return
    }
    simulation.code_unit.decl 9 in 0 function hierarchy "eval_wide_dynamic_nba.unknown_owner" <{internal}>
    simulation.func private @unknown_owner(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 9 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 8 : i32, home_region = 2 : i32}> attributes {schedule.eval.body = @unknown_net_eval} {
      simulation.return
    }
    simulation.code_unit.decl 10 in 0 function hierarchy "eval_wide_dynamic_nba.unknown_net_eval" <{internal}>
    simulation.func private @unknown_net_eval(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 10 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 8 : i32, home_region = 2 : i32}> attributes {schedule.eval.borrowed_captures, schedule.eval.raw_captures} {
      simulation.call @write_unknown_net(%arg0) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.code_unit.decl 11 in 0 function hierarchy "eval_wide_dynamic_nba.write_unknown_net" <{internal}>
    simulation.func private @write_unknown_net(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 11 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 8 : i32, home_region = 2 : i32}> {
      %net = simulation.context.net %arg0[0] : !simulation.net<!simulation.logic<1>>
      %x = simulation.logic.constant false, true : !simulation.logic<1>
      simulation.net.write %net = %x : !simulation.net<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }
  }
}

// CHECK-LABEL: module attributes
// CHECK-SAME: schedule.eval.generated
// CHECK-NOT: schedule.eval.discardable_store
// CHECK-NOT: llvm.mlir.global internal @__talos_eval_nba_valid_
// CHECK-LABEL: llvm.func @update.__talos_eval_body_0(
// The known net write contributes [1152, 1153) to the promotion scan. Without
// analyzing SimNetWriteOp this range was missing, allowing stale X/Z state to
// enter the two-state helper after an external disturbance.
// CHECK-SAME: schedule.eval.local_promotion_ranges = array<i64: 0, 1, 1088, 64, 1152, 1, 1160, 1>
// CHECK: llvm.call @touch_clock.__talos_eval_private_0
// CHECK: llvm.call @touch_net.__talos_eval_private_0
// CHECK: llvm.call @touch_driver.__talos_eval_private_0
// CHECK-LABEL: llvm.func @touch_clock(
// CHECK: llvm.call @pure_leaf
// CHECK: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-LABEL: llvm.func @touch_net(
// CHECK: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-LABEL: llvm.func @touch_driver(
// CHECK: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-LABEL: llvm.func @pure_leaf(
// CHECK-LABEL: llvm.func @update.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @touch_clock.__talos_two_state_0
// CHECK-LABEL: llvm.func @touch_clock.__talos_two_state_0(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_model_ingress_v1
// CHECK-NOT: llvm.getelementptr
// CHECK-NOT: llvm.store
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @touch_clock.__talos_eval_private_0(
// CHECK: llvm.call @pure_leaf
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_model_ingress_v1
// CHECK-NOT: llvm.getelementptr
// CHECK-NOT: llvm.store
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @touch_net.__talos_eval_private_0(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @touch_driver.__talos_eval_private_0(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1

// NO-PURE-CLONE-NOT: @pure_leaf.__talos_eval_private

// An X-valued net write is not known-state preserving and must never get a
// two-state route, even though its helper is otherwise runtime-free.
// NO-UNSAFE-TWO-STATE-NOT: @unknown_net_eval.__talos_two_state

// Forced four-state eval still isolates its publication helpers from shared
// canonical definitions. It creates no promotion ranges or two-state variants.
// FOUR-LABEL: llvm.func @update.__talos_eval_body_0(
// FOUR: llvm.call @touch_clock.__talos_eval_private_0
// FOUR: llvm.call @touch_net.__talos_eval_private_0
// FOUR: llvm.call @touch_driver.__talos_eval_private_0
// FOUR-LABEL: llvm.func @touch_clock(
// FOUR: llvm.call @talos_rt_v1_scheduler_static_transition
// FOUR-LABEL: llvm.func @touch_net(
// FOUR: llvm.call @talos_rt_v1_scheduler_static_transition
// FOUR-LABEL: llvm.func @touch_driver(
// FOUR: llvm.call @talos_rt_v1_scheduler_static_transition
// FOUR-LABEL: llvm.func @touch_clock.__talos_eval_private_0(
// FOUR: llvm.call @pure_leaf
// FOUR-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// FOUR-NOT: llvm.store
// FOUR: llvm.return
// FOUR-LABEL: llvm.func @touch_net.__talos_eval_private_0(
// FOUR-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// FOUR: llvm.return
// FOUR-LABEL: llvm.func @touch_driver.__talos_eval_private_0(
// FOUR-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// FOUR: llvm.return
// FOUR-LABEL: llvm.func @__talos_eval_dispatch_v1
