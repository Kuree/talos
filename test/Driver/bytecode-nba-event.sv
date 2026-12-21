// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 10.4.2, 15.5.5.1: a nonblocking assignment to an event makes
// it name the assigned event once the update commits, in a variable, a member,
// an element and a class property. It leaves other members alone.

typedef struct {
  int k;
  string s;
  event e;
} rec_t;

class C;
  event e;
  event ea[3];
  rec_t r;
endclass

module top;
  event e, g, h, d;
  event ea[3];
  rec_t m;
  C c = new;
  int i = 1;
  initial begin
    e <= g;
    ea[i] <= h;
    m.e <= g;
    m.k = 4;
    d <= #2 g;
    c.e <= g;
    c.ea[i] <= h;
    c.r.e <= g;
    c.r.k = 5;
    c.r.s = "later";
    #1 $display("var %0d %0d %0d %0d", e == g, ea[1] == h, m.e == g, m.k);
    $display("prop %0d %0d %0d", c.e == g, c.ea[1] == h, c.r.e == g);
    $display("kept %0d %s", c.r.k, c.r.s);
    $display("early %0d", d == g);
    #2 $display("late %0d", d == g);
    fork
      @(e) $display("e woke");
      @(c.r.e) $display("c.r.e woke");
      #1 -> g;
    join
    e <= null;
    c.e <= null;
    #1 $display("null %0d %0d", e == null, c.e == null);
  end
endmodule

// CHECK: var 1 1 1 4
// CHECK-NEXT: prop 1 1 1
// CHECK-NEXT: kept 5 later
// CHECK-NEXT: early 0
// CHECK-NEXT: late 1
// CHECK-DAG: {{^}}e woke
// CHECK-DAG: c.r.e woke
// CHECK: null 1 1
