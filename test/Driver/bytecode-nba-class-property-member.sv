// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 10.4.2: a nonblocking assignment to a member of a class
// property struct that holds a string or container updates only that member
// when it commits, so a later write to another member is kept. An event
// member still takes the event it is assigned (15.5.5.1).

typedef struct {
  int k;
  string s;
  int d[$];
} rec_t;

typedef struct {
  int k;
  string s;
  event e;
} ev_t;

class C;
  rec_t r;
  rec_t ra[3];
  ev_t v;
endclass

module top;
  C c = new;
  event g;
  int i = 1;
  initial begin
    c.r.s = "keep";
    c.r.k <= 7;
    c.r.s = "later";
    c.r.d <= '{4, 5};
    c.r.k = 1;
    c.ra[i + 1].s <= "a2";
    c.ra[2].k = 12;
    c.v.e <= g;
    #1 $display("%p", c.r);
    $display("%p", c.ra[2]);
    fork
      @(c.v.e) $display("woke");
      #1 -> g;
    join_any
  end
endmodule

// CHECK: '{k:7, s:"later", d:'{4, 5}}
// CHECK-NEXT: '{k:12, s:"a2", d:'{}}
// CHECK-NEXT: woke
