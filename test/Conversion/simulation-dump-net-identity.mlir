// RUN: env TALOS_TEST_INPUT=%s TALOS_TEST_OUTPUT=%t.off \
// RUN:   TALOS_TEST_VPI=off %obj_root/test/talos-design-database-dump-test \
// RUN:   --gtest_filter=GeneratedDesignDatabase.Dump
// RUN: FileCheck %s < %t.off

// An output port connected straight to the parent's net keeps its name as a
// net identity backed by the parent's net. The waveform database of a vpi=off
// design lists it like any other net: $dumpvars dumps every variable of a
// scope (IEEE 1800-2023 21.7.1.2, lrm-2023.txt:45099-45100) and $dumpports
// every port (21.7.3.1, lrm-2023.txt:45758-45759). The input port a is the
// case that already worked: its own net carries the port metadata.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @net_identity {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.first" vpi_kind 32
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
        hierarchy "top.p"
    simulation.net.decl 1 in 1 : !simulation.logic<1> design
        hierarchy "top.first.a"
    simulation.port.decl 0 in 1 source 1 net = true at 0
        : !simulation.logic<1> input ordinal 0 hierarchy "top.first.a"
        debug "a"
    simulation.port.decl 1 in 1 source 0 net = true at 0
        : !simulation.logic<1> output ordinal 1 hierarchy "top.first.z"
        debug "z"
    simulation.vpi_net_identity.decl 0 backed_by 0 in 1
        : !simulation.logic<1> hierarchy "top.first.z" debug "z" <{
      vpi_type = #simulation.vpi_type<kind = logic, isSigned = false,
          isFourState = true, range = [0, 0], children = [], childNames = []>
    }>
    simulation.vpi_relation.decl <kind = net_identity, id = 0 : i64>
        selector 126 handle ordinal 0 to <kind = net, id = 0 : i64>
    simulation.vpi_relation.decl <kind = port, id = 1 : i64> selector 80
        handle ordinal 0 to <kind = net_identity, id = 0 : i64>
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.dump"
    simulation.func @dump(%ctx: !simulation.context
        {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %path = simulation.string.literal "ports.evcd"
      %scope = simulation.string.literal "top.first"
      %scale = arith.constant -9 : i32
      simulation.dump.ports %ctx, %path, %scale, %scope :
          (!simulation.context, !simulation.string, i32, !simulation.string) -> ()
      simulation.return
    }
  }
}

// The identity takes the stable ID after the two physical nets, reads the
// state of top.p and carries the output port metadata (caps 0x10, ordinal 1).
// CHECK: object name=top.p kind=3 vpi_kind=36 caps=0x1 id=0 scope=top width=1 range=[0:0] state=[[P:[0-9]+]]
// CHECK: object name=top.first.a kind=3 vpi_kind=36 caps=0x9 id=1 scope=top.first width=1 {{.*}} port_ordinal=0
// CHECK-NEXT: object name=top.first.z kind=3 vpi_kind=36 caps=0x111 id=2 scope=top.first width=1 range=[0:0] state=[[P]] {{.*}} port_ordinal=1
