// RUN: talos-opt %s --elaborate-upf --verify-diagnostics --verify-each
// IEEE 1801-2018 6.45/9.8 (upf.txt:10021-10029,14929-14951): a net
// boundary needs a distinct logical source and an executable publication.
module {
  upf.supply @vdd names ["/top/VDD"] writable = true
  upf.domain @PD elements ["top.dut"] power @vdd on [] <{isolation_control = "top.iso"}>
  simulation.design @unbound {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.dut" source_definition "leaf"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design hierarchy "top.iso"
    simulation.net.decl 0 in 1 : !simulation.logic<1> design hierarchy "top.dut.q"
    // expected-error @+1 {{isolation of a net output requires an explicit port binding}}
    simulation.port.decl 0 in 1 source 0 net = true at 0 : !simulation.logic<1> output ordinal 0 hierarchy "top.dut.q"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
