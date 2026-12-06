// RUN: talos-opt %s --split-input-file --elaborate-upf --verify-diagnostics | FileCheck %s

// IEEE 1801-2018 9.5 and 9.5.3 (upf.txt:14462-14468,14498-14508):
// loss of power writes the HDL type's corrupt value to powered state.
!state = !simulation.packed_struct<[
  #simulation.field<name = "ready", type = !simulation.logic<1>, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "flag", type = !simulation.logic<1>, ordinal = 1, packedOffset = 0>
]>

module {
  upf.supply @rail names ["/top/VDD"] writable = true
  upf.domain @PD elements ["top.child"] power @rail on []
  simulation.design @packed_state {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.child" source_definition "leaf"
    simulation.storage.decl 0 in 1 : !state design hierarchy "top.child.state"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}

// CHECK-LABEL: simulation.func private @__upf_PD.loss.0.initialize
// CHECK: [[STATE:%.*]] = simulation.context.storage %{{[a-zA-Z0-9]+}}[0]
// CHECK: [[UNKNOWN:%.*]] = simulation.logic.constant 0 : i2, -1 : i2 : !simulation.logic<2>
// CHECK: [[CORRUPT:%.*]] = simulation.packed.unflatten [[UNKNOWN]]
// CHECK: simulation.ref.store [[CORRUPT]] to [[STATE]]

// -----

!state = !simulation.unpacked_struct<[
  #simulation.field<name = "ready", type = !simulation.logic<1>, ordinal = 0, packedOffset = 0>
]>

module {
  upf.supply @rail names ["/top/VDD"] writable = true
  upf.domain @PD elements ["top.child"] power @rail on []
  simulation.design @unpacked_state {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.child" source_definition "leaf"
    // expected-error @+1 {{initial UPF corruption supports packed integral state}}
    simulation.storage.decl 0 in 1 : !state design hierarchy "top.child.state"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
