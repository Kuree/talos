// RUN: talos-opt %s --elaborate-upf | FileCheck %s --implicit-check-not="UPF default driver"

// IEEE 1801-2018 4.6.4 (upf.txt:2380-2386): an internal floating
// port receives a corrupting driver. A primary input has an external
// driver, and a structural driver can legitimately drive Z.
module {
  upf.supply @rail names ["/top/VDD"] writable = true
  // CHECK-LABEL: simulation.design @ports
  simulation.design @ports {
    simulation.scope.decl 0
    simulation.scope.decl 1 parent 0 hierarchy "top"
    simulation.scope.decl 2 parent 1 hierarchy "top.child"
    simulation.net.decl 0 in 1 : !simulation.logic<1> design
    simulation.net.decl 1 in 2 : !simulation.logic<1> design
    simulation.net.decl 2 in 2 : !simulation.logic<1> design
    simulation.net.decl 3 in 2 : !simulation.logic<1> design
    simulation.net.decl 4 in 2 : !simulation.logic<4> design
    simulation.net.connect.decl 0 in 1 1[0] to 0[0] width 1 reversed = false rhs_dominates = true
    simulation.driver.decl 0 in 2 drives 2 : !simulation.logic<1> design
    simulation.driver.decl 1 in 2 drives 4 : !simulation.logic<4> design <{driven_low = 1 : i64, driven_width = 2 : i64}>
    simulation.port.decl 0 in 1 source 0 net = true at 0 : !simulation.logic<1> input ordinal 0 hierarchy "top.pad"
    simulation.port.decl 1 in 2 source 1 net = true at 0 : !simulation.logic<1> input ordinal 0 hierarchy "top.child.driven"
    simulation.port.decl 2 in 2 source 2 net = true at 0 : !simulation.logic<1> output ordinal 1 hierarchy "top.child.z"
    simulation.port.decl 3 in 2 source 3 net = true at 0 : !simulation.logic<1> input ordinal 2 hierarchy "top.child.open"
    simulation.port.decl 4 in 2 source 3 net = true at 0 : !simulation.logic<1> input ordinal 3 hierarchy "top.child.alias"
    simulation.port.decl 5 in 2 source 4 net = true at 0 : !simulation.logic<4> input ordinal 4 hierarchy "top.child.partial"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    // CHECK: simulation.driver.decl [[ID:[0-9]+]] in 2 drives 3 : !simulation.logic<1> design {{.*}}debug "UPF default driver"
    // CHECK: simulation.driver.decl [[LOW:[0-9]+]] in 2 drives 4 : !simulation.logic<4> design {{.*}}debug "UPF default driver" <{driven_low = 0 : i64, driven_width = 1 : i64}>
    // CHECK: simulation.driver.decl [[HIGH:[0-9]+]] in 2 drives 4 : !simulation.logic<4> design {{.*}}debug "UPF default driver" <{driven_low = 3 : i64, driven_width = 1 : i64}>
    // CHECK-LABEL: simulation.func @root
    // CHECK: [[HIGHVAL:%.*]] = simulation.logic.constant 7 : i4, -1 : i4 : !simulation.logic<4>
    // CHECK: [[HIGHREF:%.*]] = simulation.context.driver %{{[a-zA-Z0-9]+\[}}[[HIGH]]]
    // CHECK: simulation.driver.drive [[HIGHREF]] = [[HIGHVAL]]
    // CHECK: [[LOWVAL:%.*]] = simulation.logic.constant -2 : i4, -1 : i4 : !simulation.logic<4>
    // CHECK: [[LOWREF:%.*]] = simulation.context.driver %{{[a-zA-Z0-9]+\[}}[[LOW]]]
    // CHECK: simulation.driver.drive [[LOWREF]] = [[LOWVAL]]
    // CHECK: [[X:%.*]] = simulation.logic.constant false, true : !simulation.logic<1>
    // CHECK: [[HANDLE:%.*]] = simulation.context.driver %{{[a-zA-Z0-9]+\[}}[[ID]]]
    // CHECK: simulation.driver.drive [[HANDLE]] = [[X]]
    // CHECK: simulation.return
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<1>>
      %z = simulation.logic.constant 1 : i1, 1 : i1 : !simulation.logic<1>
      simulation.driver.drive %driver = %z : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }
  }
}
