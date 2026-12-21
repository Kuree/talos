// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 10.4.2: a nonblocking assignment to an element that a
// variable index selects below the first level of a class property, or to a
// packed member of a struct in one, updates only that part when it commits,
// so a later write to another part is kept. Such assignments used to enqueue
// the whole property as read when the assignment ran. The part is named even
// when the property has a fixed layout, where a mask over the whole failed for
// an array of reals, and inside an untagged union.

typedef struct packed {
  logic [3:0] a;
  logic [3:0] b;
} pk_t;

typedef struct {
  string s;
  pk_t p;
  int ia[2];
} box_t;

typedef struct {
  real ra[2];
  int k;
} real_t;

typedef union {
  logic [31:0] w;
  logic [7:0] b[4];
} un_t;

class C;
  box_t r;
  real rl[2][2];
  real_t rs[2][2];
  un_t u;
endclass

module top;
  C c = new;
  int i = 1;
  initial c.r.ia[i] <= 7;
  initial c.r.p.a <= 3;
  initial c.rl[1][0] <= 4.5;
  initial c.rs[1][0].k <= 5;
  initial c.u.b[1] <= 6;
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.managed.nba.enqueue
// CHECK: %[[IA:.+]] = simulation.reference_path.aggregate_slice %arg0
// CHECK: %[[IA_REF:.+]] = simulation.argument_ref.from_path %[[IA]]
// CHECK: %[[ELEMENT:.+]] = simulation.reference_path.aggregate_element %arg0, %[[IA_REF]]
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[ELEMENT]] : (i32, !simulation.reference_path<i32>)
// CHECK-NOT: simulation.managed.nba.enqueue
// CHECK: simulation.return

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.managed.nba.enqueue %
// CHECK: %[[P:.+]] = simulation.reference_path.aggregate_slice %arg0
// CHECK-NEXT: simulation.managed.nba.enqueue_masked %{{.+}} to %[[P]] mask
// CHECK: simulation.return

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-NOT: enqueue_masked
// CHECK: %[[ROW:.+]] = simulation.reference_path.aggregate_element %arg0
// CHECK: %[[ROW_REF:.+]] = simulation.argument_ref.from_path %[[ROW]]
// CHECK: %[[REAL:.+]] = simulation.reference_path.aggregate_element %arg0, %[[ROW_REF]]
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[REAL]] : (f64, !simulation.reference_path<f64>)

// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-NOT: enqueue_masked
// CHECK: %[[K:.+]] = simulation.reference_path.aggregate_slice %arg0
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[K]] : (i32, !simulation.reference_path<i32>)

// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-NOT: simulation.managed.nba.enqueue
// CHECK: %[[B:.+]] = simulation.reference_path.aggregate_slice %arg0
// CHECK: %[[B_REF:.+]] = simulation.argument_ref.from_path %[[B]]
// CHECK: %[[BYTE:.+]] = simulation.reference_path.aggregate_element %arg0, %[[B_REF]]
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[BYTE]]
