// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not talos -O0 -DCLASS_NONBLOCKING %s -o %t.class 2>&1 | FileCheck %s --check-prefix=CLASS

// IEEE 1800-2023 11.9: a member of a tagged union is assigned with the usual
// dot notation while it is the active member, also when the union is a
// container element or a class property, and also in place when the member
// is a dynamic array (7.3.2).

typedef int q_t[$];
typedef union tagged { int i; bit [7:0] b; q_t q; } u_t;
typedef struct { int x; int y; } s_t;
typedef union tagged { int i; s_t s; } pair_t;
typedef struct { pair_t u; int k; } holder_t;
class C;
  u_t p;
  pair_t r;
endclass

module top;
  u_t a;
  u_t arr[$];
  u_t fixed[2];
  C c = new;
  pair_t m;
  pair_t list[2];
  holder_t h;
  // A nonblocking write updates only the member when it commits, so a later
  // blocking write to another member stays (10.4.2).
  initial begin
    m = tagged s '{1, 1};
    list[1] = tagged s '{1, 1};
    h.u = tagged s '{1, 1};
    m.s.x <= 6;
    m.s.y = 3;
    list[1].s.x <= 6;
    list[1].s.y = 3;
    h.u.s.x <= 6;
    h.u.s.y = 3;
    #1 $display("nonblocking %p %p %p", m, list[1], h.u);
  end
`ifdef CLASS_NONBLOCKING
  // In a class property the write would commit the whole union, tag
  // included, losing a later blocking write to it or a re-tag (11.9).
  initial begin
    c.r = tagged s '{1, 1};
    c.r.s <= '{6, 6};
    c.r = tagged i 3;
  end
`endif
  initial begin
    a = tagged q '{0};
    a.q[0] = 9;
    a.q.push_back(4);
    $display("member %p", a.q);
    arr.push_back(tagged i 5);
    arr[0].i = 6;
    $display("element %0d", arr[0].i);
    fixed[1] = tagged b 1;
    fixed[1].b = 3;
    $display("fixed %0d", fixed[1].b);
    c.p = tagged b 1;
    c.p.b = 2;
    $display("property %0d", c.p.b);
    c.p = tagged q '{};
    c.p.q.push_back(7);
    $display("property queue %p", c.p.q);
  end
endmodule

// CHECK: member '{9, 4}
// CHECK-NEXT: element 6
// CHECK-NEXT: fixed 3
// CHECK-NEXT: property 2
// CHECK-NEXT: property queue '{7}
// CHECK-NEXT: nonblocking '{s:'{x:6, y:3}} '{s:'{x:6, y:3}} '{s:'{x:6, y:3}}

// CLASS: error: a nonblocking write to a member of a tagged union is supported only in a variable's own storage, since here it would commit the whole union
