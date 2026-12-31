// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 10.4.2: a nonblocking assignment can update a struct that
// holds a dynamic array or a string, or a fixed array of strings. The value
// is evaluated when the assignment executes and committed in the NBA region
// as one update per member or element, in order, instead of the assignment
// being refused. A nonblocking assignment to one such member updates only
// that member, so a later write to another member is kept, and an always_comb
// that writes it is not sensitive to it (9.2.2.2.1).

module top;
  typedef struct { int k; int d[]; } rec_t;
  rec_t r, src;
  string names[1:3], from[3];

  initial begin
    src.k = 3;
    src.d = '{1, 2};
    from = '{"x", "y", "z"};
    r <= src;
    names <= from;
  end

  rec_t m;
  initial begin
    m.d <= '{7};
    m.k = 5;
  end

  rec_t c;
  int hits;
  always_comb begin
    c.d <= {c.d, 1};
    hits = hits + 1;
  end
endmodule

// The struct is updated member by member, from the copy taken when the
// assignment executes.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[KEY:.+]] = simulation.ref.load %{{.+}} : !simulation.ref<i32> -> i32
// CHECK: %[[DATA:.+]] = simulation.container.clone
// CHECK: %[[KEY_REF:.+]] = simulation.ref.subelement %arg1{{\[\[}}0]]
// CHECK-NEXT: simulation.nba.enqueue %[[KEY]] to %[[KEY_REF]] {{.+}} : (i32, !simulation.ref<i32>)
// CHECK-NEXT: %[[DATA_REF:.+]] = simulation.ref.subelement %arg1{{\[\[}}1]]
// CHECK-NEXT: simulation.nba.enqueue %[[DATA]] to %[[DATA_REF]] {{.+}} : (!simulation.dynamic_array<i32>, !simulation.ref<!simulation.dynamic_array<i32>>)

// The string array is updated element by element over its declared range.
// CHECK: %[[NAMES:.+]] = simulation.aggregate.construct {{.+}} -> !simulation.unpacked_array<1 : 3 x !simulation.string>
// CHECK: cf.br ^[[HEADER:bb[0-9]+]](%c1_i64 : i64)
// CHECK: ^[[HEADER]](%[[INDEX:.+]]: i64):
// CHECK: %[[MORE:.+]] = arith.cmpi sle, %[[INDEX]], %c3_i64
// CHECK: cf.cond_br %[[MORE]], ^[[BODY:bb[0-9]+]], ^[[EXIT:bb[0-9]+]]
// CHECK: ^[[BODY]]:
// CHECK-NEXT: %[[NAME:.+]] = simulation.array.extract_dynamic %[[NAMES]][%[[INDEX]]]
// CHECK-NEXT: %[[NAME_REF:.+]] = simulation.ref.array_element %arg3[%[[INDEX]]]
// CHECK-NEXT: simulation.nba.enqueue %[[NAME]] to %[[NAME_REF]] {{.+}} : (!simulation.string, !simulation.ref<!simulation.string>)
// CHECK: arith.addi %[[INDEX]]
// CHECK: cf.br ^[[HEADER]]
// CHECK: ^[[EXIT]]:
// CHECK-NEXT: simulation.return

// Only the dynamic array member is enqueued; the blocking write to k stays.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[MEMBER:.+]] = simulation.ref.subelement %arg1{{\[\[}}1]]
// CHECK-NOT: simulation.nba.enqueue
// CHECK: simulation.nba.enqueue %{{.+}} to %[[MEMBER]] {{.+}} : (!simulation.dynamic_array<i32>, !simulation.ref<!simulation.dynamic_array<i32>>)
// CHECK-NOT: simulation.nba.enqueue
// CHECK: %[[KEY:.+]] = simulation.ref.subelement %arg1{{\[\[}}0]]
// CHECK-NEXT: simulation.ref.store %c5_i32 to %[[KEY]]
// CHECK-NOT: simulation.nba.enqueue
// CHECK: simulation.return

// Both reads are of variables the always_comb writes. It runs once
// and does not wait for the contents of the array it replaces (9.2.2.2.1).
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[ARRAY:.+]] = simulation.ref.subelement %arg1{{\[\[}}1]]
// CHECK: simulation.nba.enqueue %{{.+}} to %[[ARRAY]]
// CHECK-NOT: simulation.managed.watch
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
