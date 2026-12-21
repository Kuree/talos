// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.4.5: a write through an index with an x or z bit writes
// nothing. A nonblocking assignment to an element of a class property array
// used to read those bits as 0 and write an element.

class C;
  int a[4];
endclass

module top;
  C c = new;
  logic [1:0] x;
  initial c.a[x] <= 7;
endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[OUTSIDE:.+]] = arith.constant -9223372036854775808 : i64
// CHECK: %[[KNOWN:.+]] = simulation.logic.compare case_eq
// CHECK: %[[INDEX:.+]] = arith.select %[[KNOWN]], %{{.+}}, %[[OUTSIDE]] : i64
// CHECK: %[[ELEMENT:.+]] = simulation.reference_path.aggregate_element %arg0, %{{.+}}, %[[INDEX]]
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[ELEMENT]]
