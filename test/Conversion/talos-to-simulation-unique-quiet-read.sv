// RUN: talos -emit-sim %s | FileCheck %s

// IEEE 1800-2023 7.8.6, 7.12.1: four-state unique() looks up the inner value
// set with a single quiet associative read rather than assoc.exists + read.

// CHECK: %[[OUTER:.*]] = simulation.assoc.create
// CHECK-NOT: simulation.assoc.exists %[[OUTER]]
// CHECK: %[[SET:.*]] = simulation.assoc.read %[[OUTER]], {{.*}} <{quiet}>
// CHECK: simulation.managed.is_null %[[SET]]
module top;
  logic [7:0] d[32];
  logic [7:0] q[$];
  initial begin
    foreach (d[k]) d[k] = k % 8;
    q = d.unique();
    $display("%0d", q.size());
  end
endmodule
