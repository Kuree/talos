// RUN: talos-opt %s --elaborate-upf --verify-diagnostics | FileCheck %s --implicit-check-not=simulation.driver.decl

// IEEE 1801-2018 4.6.4 (upf.txt:2380-2386) requires a persistent default
// driver. A simulation inventory with no executable root cannot drive it.
// CHECK-LABEL: simulation.design @inventory
module {
  upf.contexts ["top"]
  simulation.design @inventory {
    simulation.scope.decl 0
    simulation.scope.decl 1 parent 0 hierarchy "top"
    simulation.scope.decl 2 parent 1 hierarchy "top.child"
    simulation.net.decl 0 in 2 : !simulation.logic<1> design
    // expected-warning @+1 {{UPF default driver requires a design initializer}}
    simulation.port.decl 0 in 2 source 0 net = true at 0 : !simulation.logic<1> input ordinal 0 hierarchy "top.child.open"
  }
}
