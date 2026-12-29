// RUN: talos -emit-sim %s | FileCheck %s

// IEEE 1800-2023 7.8.6, 7.8.7: an operation that allocates a nonexistent entry
// does not read it, so that no warning is due. It looks the entry up once.
// Reading an entry warns.

// CHECK-NOT: simulation.assoc.exists
// CHECK-NOT: simulation.assoc.has_default
// CHECK: simulation.assoc.read {{.*}} <{quiet}>
// CHECK-NOT: simulation.assoc.exists
// CHECK-NOT: simulation.assoc.has_default
// CHECK: simulation.assoc.write
// CHECK-NOT: simulation.assoc.exists
// CHECK-NOT: simulation.assoc.has_default
// CHECK: simulation.assoc.read {{.*}} <{quiet}>
// CHECK-NOT: simulation.assoc.exists
// CHECK-NOT: simulation.assoc.has_default
// CHECK: simulation.assoc.write
// CHECK: simulation.assoc.read
// CHECK-NOT: quiet
// CHECK: simulation.display
module top;
  typedef struct {int a, b;} pair;
  int count[int];
  pair pairs[int];
  int key;
  initial begin
    count[key]++;
    pairs[key].b = 3;
    $display("%0d", count[key]);
  end
endmodule
