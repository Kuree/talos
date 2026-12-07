// RUN: talos-opt %s --elaborate-upf --verify-diagnostics --verify-each
// IEEE 1801-2018 6.57 (upf.txt:12471-12478) replays a fresh activation.
// A value sampled by the startup activation cannot be rebound on recovery.
module {
  upf.supply @p names ["/top/VDD"] writable = true
  upf.domain @PD elements ["top.dut"] power @p on []
  upf.replay <{domain = @PD, excluded = []}>
  simulation.design @capture {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.dut" source_definition "leaf"
    simulation.code_unit.decl 2 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 1 in 1 initial hierarchy "top.dut.initial"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 2 : i64}> {
      %sample = simulation.time.now %ctx
      // expected-error@+1 {{UPF replay cannot rebind an initial-block capture}}
      %process = simulation.spawn @init(%ctx, %sample) : !simulation.context, i64 -> !simulation.process
      simulation.return
    }
    simulation.func private @init(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %sample: i64 {simulation.capture_kind = 2 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
