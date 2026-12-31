// RUN: talos -emit-sim %s | FileCheck %s

// An unpacked array of packed unions read through its two-state member
// beside an event uses one direct converted span wait without per-element
// observers (IEEE 1800-2023 6.11.2, 7.3.1, 9.4.2).
module top;
  typedef union packed { logic [15:0] raw; bit [15:0] b; } U;
  U a[4];
  wire U n = a[0];
  event ev;
  int r1, r2;

  always_comb r1 = a[0].b + a[1].b + a[2].b + a[3].b + ev.triggered;
  always_comb r2 = n.b[5] + (n.raw[0] === 1'b1) + ev.triggered;
endmodule

// CHECK-NOT: $changed_argument
// CHECK: simulation.observer.bind @{{[^ ]*}}$reported_reads values({{.*}}!simulation.ref<!simulation.unpacked_array<0 : 3 x !simulation.packed_union{{.*}}>>, !simulation.managed_watch, !simulation.managed_watch) captures 0 direct converted 1 : !simulation.observer<i1>
// CHECK-NOT: $changed_argument
// CHECK: simulation.observer.bind @{{[^ ]*}}$reported_reads values({{.*}}!simulation.net<!simulation.logic<1>>, !simulation.net<!simulation.logic<1>>, !simulation.managed_watch, !simulation.managed_watch) captures 0 direct converted 1 : !simulation.observer<i1>
