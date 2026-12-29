// RUN: talos -emit-sim %s | FileCheck %s

// IEEE 1800-2023 9.3.2, 12.6: an outlined fork branch preserves the local
// binding of a pattern variable bound inside the branch and allocates it when
// the pattern matches.

module top;
  initial fork
    if (1'b1 matches .n)
      $display("%b", n);
  join
endmodule

// CHECK: simulation.func private @{{.*}}fork{{.*}}(%arg0: !simulation.context
// CHECK: %true = arith.constant true
// CHECK: simulation.display %arg0 to {{.*}}(%{{.*}}, %true)
