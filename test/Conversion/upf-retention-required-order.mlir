// RUN: not talos-opt %s --elaborate-upf 2>&1 | FileCheck %s

// IEEE 1801-2018 5.6: several objects may require that the same state is
// retained. The error names the first one in the order of the design.

module {
  upf.supply @p names ["/top/P"] writable = false <{always_on = true, initial_value = 4000001 : i64}>
  upf.supply @g names ["/top/G"] writable = false <{always_on = true, initial_value = 1 : i64}>
  upf.supply @r names ["/top/R"] writable = true
  upf.supply_set @primary functions {power = @p, ground = @g, nwell = @g, pwell = @g, deepnwell = @g, deeppwell = @g} required ["power", "ground"] {owner = @PD, associated = [@local]}
  upf.supply_set @local functions {power = @p, ground = @g, nwell = @g, pwell = @g, deepnwell = @g, deeppwell = @g} required ["power", "ground"] {owner = @PD, strategy = "R", associated = [@primary]}
  upf.supply_set @ret functions {power = @r, ground = @g, nwell = @g, pwell = @g, deepnwell = @g, deeppwell = @g} required ["power", "ground"] {owner = @PD, strategy = "R"}
  upf.domain @PD elements ["top.dut"] power @p on [] <{ground = @g, primary = @primary, policies = [@primary], retentions = [#upf.retention<name = "R", scope = "top", elements = [], excluded = [], retentionSupply = @ret, primarySupply = @local, noRetention = true, domainDefault = true>]}>
  // CHECK: :[[#@LINE+1]]:3: error: UPF_retention=required state is not retained by a domain strategy (IEEE 1801-2018 5.6): top.dut.a.b.c.d.e.q
  upf.design_attributes <path = "top.dut.a.b.c", kind = instance> <{retention = 0 : i32}>
  upf.design_attributes <path = "top.dut.a.b.c.d", kind = instance> <{retention = 0 : i32}>
  upf.design_attributes <path = "top.dut.a", kind = instance> <{retention = 0 : i32}>
  upf.design_attributes <path = "top.dut.a.b.c.d.e", kind = instance> <{retention = 0 : i32}>
  upf.design_attributes <path = "top.dut", kind = instance> <{retention = 0 : i32}>
  upf.design_attributes <path = "top.dut.a.b", kind = instance> <{retention = 0 : i32}>
  upf.design_attributes <path = "top.dut.a.b.c.d.e.q", kind = signal> <{retention = 0 : i32}>
  simulation.design @required {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.dut" source_definition "leaf"
    simulation.scope.decl 2 parent 1 hierarchy "top.dut.a"
    simulation.scope.decl 3 parent 2 hierarchy "top.dut.a.b"
    simulation.scope.decl 4 parent 3 hierarchy "top.dut.a.b.c"
    simulation.scope.decl 5 parent 4 hierarchy "top.dut.a.b.c.d"
    simulation.scope.decl 6 parent 5 hierarchy "top.dut.a.b.c.d.e"
    simulation.storage.decl 0 in 6 : i8 design hierarchy "top.dut.a.b.c.d.e.q"
    simulation.storage.decl 1 in 0 : i1 design hierarchy "top.clk"
    simulation.code_unit.decl 2 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 1 in 1 always hierarchy "top.dut.writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 2 : i64}> {
      %process = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %clk = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.repeating_always_wait} : !simulation.ref<i1>
    ^body:
      %value = arith.constant 1 : i8
      simulation.nba.enqueue %value to %q : (i8, !simulation.ref<i8>) -> ()
      cf.br ^wait
    }
  }
}
