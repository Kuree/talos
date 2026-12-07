// RUN: talos-opt %s --split-input-file --elaborate-upf --verify-diagnostics --verify-each
// IEEE 1801-2018 6.15 (upf.txt:6463-6469) permits one supply root per port.
module {
  upf.supply @first names ["/top/first"] writable = true
  // expected-error @+1 {{requires a compatible HDL variable input: top.pin}}
  upf.hdl_supply_input @first to "top.pin"
  simulation.design @invalid {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.pin"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}

// -----

!supply = !simulation.packed_struct<[
  #simulation.field<name = "state", type = i32, ordinal = 0, packedOffset = 32>,
  #simulation.field<name = "voltage", type = i32, ordinal = 1, packedOffset = 0>
]>
module {
  upf.supply @first names ["/top/first"] writable = true
  upf.supply @second names ["/top/second"] writable = true
  upf.hdl_supply_input @first to "top.pin"
  // expected-error @+1 {{HDL supply input has multiple resolved sources}}
  upf.hdl_supply_input @second to "top.pin"
  simulation.design @invalid {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !supply design hierarchy "top.pin"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}

// -----

!supply = !simulation.packed_struct<[
  #simulation.field<name = "state", type = i32, ordinal = 0, packedOffset = 32>,
  #simulation.field<name = "voltage", type = i32, ordinal = 1, packedOffset = 0>
]>
module {
  upf.supply @first names ["/top/first"] writable = true
  upf.supply @second names ["/top/second"] writable = true <{hdl_object = "top.pin"}>
  // expected-error @+1 {{HDL supply input is also implemented by another root}}
  upf.hdl_supply_input @first to "top.pin"
  simulation.design @invalid {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !supply design hierarchy "top.pin"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
