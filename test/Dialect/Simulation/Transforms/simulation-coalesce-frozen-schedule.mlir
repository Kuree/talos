// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=off}))' | FileCheck %s

// A frozen schedule embedded in a nested design attribute or an ancestor
// module attribute must prevent continuous-driver coalescing from mutating
// scheduled processes and drivers.

// CHECK-LABEL: simulation.design @embedded_graph_coalesce
// CHECK-NOT: @bit0.coalesced
// CHECK: simulation.spawn @bit0(
// CHECK: simulation.spawn @bit1(
module {
  simulation.design @embedded_graph_coalesce attributes {test.plan = {source = #schedule.graph<version = 1, vpi = off, workers = 1, nodes = [], edges = [], regions = [#schedule.region<kind = active, groups = []>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>}} {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
    simulation.net.decl 0 in 0 : !simulation.packed_array<3 : 0 x i1> design
    simulation.net.decl 1 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.driver.decl 0 in 0 drives 1 : !simulation.packed_array<1 : 0 x i1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 1 in 0 drives 1 : !simulation.packed_array<1 : 0 x i1> design <{driven_low = 1 : i64, driven_width = 1 : i64}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %d0 = simulation.context.net %ctx[0] : !simulation.net<!simulation.packed_array<3 : 0 x i1>>
      %o0 = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.packed_array<1 : 0 x i1>>
      %p0 = simulation.spawn @bit0(%ctx, %d0, %o0) : !simulation.context, !simulation.net<!simulation.packed_array<3 : 0 x i1>>, !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.process
      %d1 = simulation.context.net %ctx[0] : !simulation.net<!simulation.packed_array<3 : 0 x i1>>
      %o1 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.packed_array<1 : 0 x i1>>
      %p1 = simulation.spawn @bit1(%ctx, %d1, %o1) : !simulation.context, !simulation.net<!simulation.packed_array<3 : 0 x i1>>, !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.process
      simulation.return
    }
    simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !simulation.net<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %o: !simulation.driver<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %v0 = simulation.net.extract %d from 0 : !simulation.net<!simulation.packed_array<3 : 0 x i1>> -> !simulation.net<i1>
      %b0 = simulation.net.read %v0 : !simulation.net<i1> -> i1
      %t = simulation.driver.extract %o from 0 : !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.driver<i1>
      simulation.driver.drive %t = %b0 : !simulation.driver<i1>, i1
      simulation.suspend.any %v0 edges [0] to ^body : !simulation.net<i1>
    }
    simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !simulation.net<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %o: !simulation.driver<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %v0 = simulation.net.extract %d from 1 : !simulation.net<!simulation.packed_array<3 : 0 x i1>> -> !simulation.net<i1>
      %b0 = simulation.net.read %v0 : !simulation.net<i1> -> i1
      %t = simulation.driver.extract %o from 1 : !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.driver<i1>
      simulation.driver.drive %t = %b0 : !simulation.driver<i1>, i1
      simulation.suspend.any %v0 edges [0] to ^body : !simulation.net<i1>
    }
  }
}

// -----

// CHECK-LABEL: simulation.design @module_plan_coalesce
// CHECK-NOT: @bit0.coalesced
// CHECK: simulation.spawn @bit0(
// CHECK: simulation.spawn @bit1(
module attributes {test.plan = {source = #schedule.graph<version = 1, vpi = off, workers = 1, nodes = [], edges = [], regions = [#schedule.region<kind = active, groups = []>, #schedule.region<kind = nba, groups = []>, #schedule.region<kind = observed, groups = []>, #schedule.region<kind = reactive, groups = []>, #schedule.region<kind = postponed, groups = []>]>}} {
  simulation.design @module_plan_coalesce {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
    simulation.net.decl 0 in 0 : !simulation.packed_array<3 : 0 x i1> design
    simulation.net.decl 1 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.driver.decl 0 in 0 drives 1 : !simulation.packed_array<1 : 0 x i1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 1 in 0 drives 1 : !simulation.packed_array<1 : 0 x i1> design <{driven_low = 1 : i64, driven_width = 1 : i64}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %d0 = simulation.context.net %ctx[0] : !simulation.net<!simulation.packed_array<3 : 0 x i1>>
      %o0 = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.packed_array<1 : 0 x i1>>
      %p0 = simulation.spawn @bit0(%ctx, %d0, %o0) : !simulation.context, !simulation.net<!simulation.packed_array<3 : 0 x i1>>, !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.process
      %d1 = simulation.context.net %ctx[0] : !simulation.net<!simulation.packed_array<3 : 0 x i1>>
      %o1 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.packed_array<1 : 0 x i1>>
      %p1 = simulation.spawn @bit1(%ctx, %d1, %o1) : !simulation.context, !simulation.net<!simulation.packed_array<3 : 0 x i1>>, !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.process
      simulation.return
    }
    simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !simulation.net<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %o: !simulation.driver<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %v0 = simulation.net.extract %d from 0 : !simulation.net<!simulation.packed_array<3 : 0 x i1>> -> !simulation.net<i1>
      %b0 = simulation.net.read %v0 : !simulation.net<i1> -> i1
      %t = simulation.driver.extract %o from 0 : !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.driver<i1>
      simulation.driver.drive %t = %b0 : !simulation.driver<i1>, i1
      simulation.suspend.any %v0 edges [0] to ^body : !simulation.net<i1>
    }
    simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !simulation.net<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %o: !simulation.driver<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %v0 = simulation.net.extract %d from 1 : !simulation.net<!simulation.packed_array<3 : 0 x i1>> -> !simulation.net<i1>
      %b0 = simulation.net.read %v0 : !simulation.net<i1> -> i1
      %t = simulation.driver.extract %o from 1 : !simulation.driver<!simulation.packed_array<1 : 0 x i1>> -> !simulation.driver<i1>
      simulation.driver.drive %t = %b0 : !simulation.driver<i1>, i1
      simulation.suspend.any %v0 edges [0] to ^body : !simulation.net<i1>
    }
  }
}
