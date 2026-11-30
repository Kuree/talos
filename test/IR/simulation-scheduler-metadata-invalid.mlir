// RUN: talos-opt --split-input-file --verify-diagnostics %s

simulation.design @wrong_ingress <{
  compute_graph = #schedule.graph<
    version = 1, vpi = off, workers = 1,
    nodes = [#schedule.fragment<id = 0, function = @watch, block = 0,
      region = active, action = suspend_edge, tier = native, cost = 1,
      lane = 0, twoState = false, effects = [
        #schedule.effect<effect = watch, resource = storage,
          target = descriptor, descriptor = 7, formal = 0, low = 0,
          width = 1, dynamic = false, deferred = false,
          trigger = posedge>]>],
    edges = [], regions = [
      #schedule.region<kind = active, groups = [
        #schedule.group<fragments = [0], schedule = acyclic,
          feedback = []>]>,
      #schedule.region<kind = nba, groups = []>,
      #schedule.region<kind = observed, groups = []>,
      #schedule.region<kind = reactive, groups = []>,
      #schedule.region<kind = postponed, groups = []>]>
}> attributes {
  // expected-error @+1 {{scheduler ingress is invalid or duplicated}}
  schedule.three_tier_schedule = #schedule.three_tier_schedule<
    version = 1, sourceGraph = #schedule.graph<
      version = 1, vpi = off, workers = 1,
      nodes = [#schedule.fragment<id = 0, function = @watch, block = 0,
        region = active, action = suspend_edge, tier = native, cost = 1,
        lane = 0, twoState = false, effects = [
          #schedule.effect<effect = watch, resource = storage,
            target = descriptor, descriptor = 7, formal = 0, low = 0,
            width = 1, dynamic = false, deferred = false,
            trigger = posedge>]>],
      edges = [], regions = [
        #schedule.region<kind = active, groups = [
          #schedule.group<fragments = [0], schedule = acyclic,
            feedback = []>]>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>]>,
    ownerCount = 2, triggers = [
      #schedule.trigger_group<id = 0, key = <resource = storage,
        descriptor = 7, low = 0, width = 1, edge = posedge>>,
      #schedule.trigger_group<id = 1, key = <resource = storage,
        descriptor = 7, low = 0, width = 1, edge = negedge>>],
    kernels = [#schedule.scheduled_kernel<id = 0, owner = 0,
      readyBit = 0, tier = tier1, region = active, schedule = acyclic,
      shared = false, loweringReady = true, twoStateEligible = false,
      promotionRoots = [], fragments = [0]>], roots = [], ingress = [
        #schedule.scheduler_ingress<trigger = 1, owner = 0, readyBit = 0,
          fragment = 0>]>
} {
  simulation.scope.decl 0
}

// -----

module attributes {
  // expected-error @+1 {{effect packed range overflows}}
  test.effect = #schedule.effect<effect = read, resource = storage,
    target = descriptor, descriptor = 0, formal = 0,
    low = 18446744073709551615, width = 2, dynamic = false,
    deferred = false, trigger = none>
}

// -----

simulation.design @wrong_root <{
  compute_graph = #schedule.graph<
    version = 1, vpi = off, workers = 1,
    nodes = [#schedule.fragment<id = 0, function = @writer, block = 0,
      region = active, action = terminate, tier = native, cost = 1,
      lane = 0, twoState = false, effects = [
        #schedule.effect<effect = write, resource = storage,
          target = descriptor, descriptor = 9, formal = 0, low = 0,
          width = 8, dynamic = false, deferred = false, trigger = none>]>],
    edges = [], regions = [
      #schedule.region<kind = active, groups = [
        #schedule.group<fragments = [0], schedule = acyclic,
          feedback = []>]>,
      #schedule.region<kind = nba, groups = []>,
      #schedule.region<kind = observed, groups = []>,
      #schedule.region<kind = reactive, groups = []>,
      #schedule.region<kind = postponed, groups = []>]>
}> attributes {
  // expected-error @+1 {{scheduled-root owner or tier disagrees with writers}}
  schedule.three_tier_schedule = #schedule.three_tier_schedule<
    version = 1, sourceGraph = #schedule.graph<
      version = 1, vpi = off, workers = 1,
      nodes = [#schedule.fragment<id = 0, function = @writer, block = 0,
        region = active, action = terminate, tier = native, cost = 1,
        lane = 0, twoState = false, effects = [
          #schedule.effect<effect = write, resource = storage,
            target = descriptor, descriptor = 9, formal = 0, low = 0,
            width = 8, dynamic = false, deferred = false, trigger = none>]>],
      edges = [], regions = [
        #schedule.region<kind = active, groups = [
          #schedule.group<fragments = [0], schedule = acyclic,
            feedback = []>]>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>]>,
    ownerCount = 1, triggers = [], kernels = [
      #schedule.scheduled_kernel<id = 0, owner = 0, readyBit = 0,
        tier = tier1, region = active, schedule = acyclic, shared = true,
        loweringReady = true, twoStateEligible = false,
        promotionRoots = [], fragments = [0]>], roots = [
      #schedule.scheduled_root<resource = storage, descriptor = 9,
        low = 0, width = 8, owner = 0, tier = tier3>], ingress = []>
} {
  simulation.scope.decl 0
}

// -----

simulation.design @arbitrary_mixed_writer_owner <{
  compute_graph = #schedule.graph<
    version = 1, vpi = off, workers = 1,
    nodes = [
      #schedule.fragment<id = 0, function = @writer0, block = 0,
        region = active, action = terminate, tier = native, cost = 1,
        lane = 0, twoState = false, effects = [
          #schedule.effect<effect = write, resource = storage,
            target = descriptor, descriptor = 10, formal = 0, low = 0,
            width = 8, dynamic = false, deferred = false, trigger = none>]>,
      #schedule.fragment<id = 1, function = @writer1, block = 0,
        region = active, action = terminate, tier = native, cost = 1,
        lane = 0, twoState = false, effects = [
          #schedule.effect<effect = write, resource = storage,
            target = descriptor, descriptor = 10, formal = 0, low = 0,
            width = 8, dynamic = false, deferred = false, trigger = none>]>],
    edges = [], regions = [
      #schedule.region<kind = active, groups = [
        #schedule.group<fragments = [0], schedule = acyclic,
          feedback = []>,
        #schedule.group<fragments = [1], schedule = acyclic,
          feedback = []>]>,
      #schedule.region<kind = nba, groups = []>,
      #schedule.region<kind = observed, groups = []>,
      #schedule.region<kind = reactive, groups = []>,
      #schedule.region<kind = postponed, groups = []>]>
}> attributes {
  // Owner 2 is the canonical lowest-common barrier.  Owner 3 is unused and
  // must not be accepted merely because it is not a kernel owner.
  // expected-error @+1 {{scheduled-root owner or tier disagrees with writers}}
  schedule.three_tier_schedule = #schedule.three_tier_schedule<
    version = 1, sourceGraph = #schedule.graph<
      version = 1, vpi = off, workers = 1,
      nodes = [
        #schedule.fragment<id = 0, function = @writer0, block = 0,
          region = active, action = terminate, tier = native, cost = 1,
          lane = 0, twoState = false, effects = [
            #schedule.effect<effect = write, resource = storage,
              target = descriptor, descriptor = 10, formal = 0, low = 0,
              width = 8, dynamic = false, deferred = false, trigger = none>]>,
        #schedule.fragment<id = 1, function = @writer1, block = 0,
          region = active, action = terminate, tier = native, cost = 1,
          lane = 0, twoState = false, effects = [
            #schedule.effect<effect = write, resource = storage,
              target = descriptor, descriptor = 10, formal = 0, low = 0,
              width = 8, dynamic = false, deferred = false,
              trigger = none>]>],
      edges = [], regions = [
        #schedule.region<kind = active, groups = [
          #schedule.group<fragments = [0], schedule = acyclic,
            feedback = []>,
          #schedule.group<fragments = [1], schedule = acyclic,
            feedback = []>]>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>]>,
    ownerCount = 4, triggers = [], kernels = [
      #schedule.scheduled_kernel<id = 0, owner = 0, readyBit = 0,
        tier = tier1, region = active, schedule = acyclic, shared = true,
        loweringReady = true, twoStateEligible = false,
        promotionRoots = [], fragments = [0]>,
      #schedule.scheduled_kernel<id = 1, owner = 1, readyBit = 0,
        tier = tier2, region = active, schedule = acyclic, shared = true,
        loweringReady = true, twoStateEligible = false,
        promotionRoots = [], fragments = [1]>], roots = [
      #schedule.scheduled_root<resource = storage, descriptor = 10,
        low = 0, width = 8, owner = 3, tier = tier2>], ingress = []>
} {
  simulation.scope.decl 0
}
