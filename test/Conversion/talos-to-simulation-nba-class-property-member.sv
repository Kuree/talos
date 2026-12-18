// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 10.4.2: a nonblocking assignment to a member of a class
// property struct that holds a string or container updates only that member
// when it commits, also inside an element of an array property, so a later
// write to another member is kept. Such assignments used to enqueue the whole
// struct as read when the assignment ran.

typedef struct {
  int k;
  string s;
} rec_t;

class C;
  rec_t r;
  rec_t ra[2];
endclass

module top;
  C c = new;
  int i = 1;
  initial begin
    c.r.s <= "s";
    c.r.k <= 2;
    c.ra[i].s <= "e";
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.managed.nba.enqueue
// CHECK: %[[R:.+]] = simulation.class.field_ref
// CHECK-NEXT: %[[R_REF:.+]] = simulation.argument_ref.from_managed %[[R]]
// CHECK-NEXT: %[[S:.+]] = simulation.reference_path.aggregate_slice %arg0, %[[R_REF]] <{{.+}}bit_offset = 64
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[S]] : (!simulation.string, !simulation.reference_path<!simulation.string>)
// CHECK-NEXT: %[[K:.+]] = simulation.reference_path.aggregate_slice %arg0, %[[R_REF]] <{{.+}}bit_offset = 0
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[K]] : (i32, !simulation.reference_path<i32>)
// CHECK: %[[RA:.+]] = simulation.class.field_ref
// CHECK: %[[RA_REF:.+]] = simulation.argument_ref.from_managed %[[RA]]
// CHECK: %[[ELEMENT:.+]] = simulation.reference_path.aggregate_element %arg0, %[[RA_REF]]
// CHECK-NEXT: %[[ELEMENT_REF:.+]] = simulation.argument_ref.from_path %[[ELEMENT]]
// CHECK-NEXT: %[[ES:.+]] = simulation.reference_path.aggregate_slice %arg0, %[[ELEMENT_REF]]
// CHECK-NEXT: simulation.reference_path.nba.enqueue %{{.+}} to %[[ES]] : (!simulation.string, !simulation.reference_path<!simulation.string>)
// CHECK-NOT: simulation.managed.nba.enqueue
// CHECK: simulation.return
