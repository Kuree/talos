// RUN: talos -emit-sim %s | FileCheck %s

// IEEE 1800-2023 7.12.1: unique() of a 4-state array keeps one table of values
// for each pattern of unknown bits. It looks the table of an element up once,
// and that the table is not there yet is no read of a nonexistent entry (7.8.6).

// CHECK-NOT: simulation.assoc.exists
// CHECK: %[[TABLE:.*]] = simulation.assoc.read {{.*}} <{quiet}> {{.*}} -> !simulation.assoc
// CHECK-NEXT: simulation.managed.is_null %[[TABLE]]
// CHECK: simulation.assoc.exists %[[TABLE]]
// CHECK-NOT: simulation.assoc.exists
// CHECK: simulation.assoc.write %[[TABLE]]
// CHECK-NOT: simulation.assoc.exists
module top;
  logic [7:0] values[16];
  logic [7:0] distinct[$];
  initial begin
    distinct = values.unique();
    $display("%0d", distinct.size());
  end
endmodule
