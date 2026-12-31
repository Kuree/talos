// RUN: talos -O0 -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2: direct real event controls stay direct waits
// rather than branching to or lowering as computed observers.

// CHECK-NOT: simulation.suspend.observe
// CHECK-DAG: simulation.suspend.change %{{.+}} to ^bb{{[0-9]+}} {{.*}} : !simulation.ref<f64>
// CHECK-DAG: simulation.suspend.any %{{.+}}, %{{.+}} edges [0, 0] to ^bb{{[0-9]+}} {{.*}} : !simulation.ref<f64>, !simulation.ref<i1>
// CHECK-DAG: simulation.suspend.edge_iff change %{{.+}} iff %{{.+}} to ^bb{{[0-9]+}} {{.*}} : !simulation.ref<f64>, !simulation.ref<i1>

module top;
  real q;
  bit t, en;
  int a, b, c;
  always @(q) a++;
  always @(q or t) b++;
  always @(q iff en) c++;
endmodule
