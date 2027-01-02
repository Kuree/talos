// RUN: talos-opt %s --test-talos-net-connectivity -o /dev/null 2>&1 | FileCheck %s

// CHECK: design @net_topo single=[0] partitioned=[0]
// CHECK-NEXT: bit 1[0] canonical=1[0] dominance=unique(2[0])
// CHECK-NEXT: bit 1[1] canonical=1[1] dominance=unique(2[1])
// CHECK-NEXT: bit 2[0] canonical=1[0] dominance=unique(2[0])
// CHECK-NEXT: bit 2[1] canonical=1[1] dominance=unique(2[1])

module {
  simulation.design @net_topo {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : i4 design
    simulation.net.decl 1 in 0 : i2 design
    simulation.net.decl 2 in 0 : i2 design
    simulation.driver.decl 0 in 0 drives 0 : i4 design
    simulation.net.connect.decl 0 in 0 1[0] to 2[0] width 2 reversed = false rhs_dominates = true
  }
}
