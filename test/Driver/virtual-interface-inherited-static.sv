// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=RESULT

// Both subclasses inherit the same static property (8.9, 8.13).
// Both valid receiver branches lead to one increment of its capture.
class Base; static int total; endclass
interface Bus;
  class Cell extends Base; endclass
  Cell o = new;
endinterface
module top;
  Bus a(), b();
  virtual Bus v;
  initial begin
    repeat (2) begin
      if (v == null) v = a; else v = b;
      v.o.total++;
    end
    $display("%0d %0d", a.o.total, b.o.total);
  end
endmodule
// CHECK: simulation.virtual_interface.scope
// CHECK: %[[OLD:[0-9]+]] = simulation.ref.load %arg[[REF:[0-9]+]] : !simulation.ref<i32>
// CHECK: %[[SUM:[0-9]+]] = arith.addi %[[OLD]],
// CHECK: simulation.ref.store %[[SUM]] to %arg[[REF]] : i32
// CHECK-NOT: simulation.ref.store {{.*}} to %arg[[REF]] : i32
// RESULT: 2 2
