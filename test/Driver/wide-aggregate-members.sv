// RUN: talos -O0 %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: talos -O3 %s -o %t.3
// RUN: %t.3 | FileCheck %s

// A union or struct wider than 4096 bits gives the same values as a narrow one:
// the 2-state parts of a member read the X and Z bits of another member as 0,
// and those beside a tagged union keep what was written (IEEE 1800-2023 6.11.2,
// 7.3). Such a value can also come from a conditional operator, a mailbox or an
// early return.
module top;
  localparam N = 200;
  typedef struct {
    int a;
    logic [31:0] b;
  } mix_t;
  typedef union {
    logic [31:0] l[N];
    mix_t m[N/2];
  } union_t;
  typedef struct {
    int p;
    union_t u;
  } outer_t;
  typedef union tagged {
    int A;
    logic [31:0] B;
  } tag_t;
  typedef struct {
    int n;
    mix_t w[N/2];
  } inner_t;
  typedef struct {
    int a;
    tag_t t;
    inner_t i;
  } beside_t;
  typedef union {
    logic [31:0] raw[N+8];
    beside_t s;
  } tagged_t;
  typedef struct {
    string s;
    int n;
    int q[$];
    logic [31:0] a[N];
  } packet_t;
  class holder;
    union_t u;
    tagged_t t;
  endclass
  union_t u, q[$], aa[int];
  outer_t o, o2;
  mix_t ma[N/2], one;
  tagged_t t, tq[$];
  beside_t s;
  inner_t i;
  holder c = new;
  mailbox #(packet_t) mb = new;
  packet_t p, p2;
  bit sel;
  int k;

  function automatic union_t fill(int n);
    union_t r;
    foreach (r.l[j]) r.l[j] = {16'hxz01, 16'(j + n)};
    return r;
  endfunction
  function automatic tagged_t beside(int n);
    tagged_t r;
    foreach (r.raw[j]) r.raw[j] = 'z;
    r.s.a = n;
    r.s.t = tagged A (n + 1);
    r.s.i.n = n + 2;
    foreach (r.s.i.w[j]) r.s.i.w[j].a = n + j;
    return r;
  endfunction
  function automatic inner_t inner(tagged_t v);
    return v.s.i;
  endfunction
  function automatic outer_t early(int n);
    outer_t r;
    r.p = n;
    if (n == 3) return r;
    r.p = n + 10;
    return r;
  endfunction
  function automatic void show(string name);
    $display("%s %h %h %h", name, ma[0].a, ma[1].a, ma[1].b);
  endfunction
  function automatic void tags(string name, beside_t v);
    if (v.t matches tagged A .x)
      $display("%s %0d %0d %0d %0d", name, v.a, x, v.i.n, v.i.w[9].a);
  endfunction

  initial begin
    u = fill(0);
    ma = u.m;
    // CHECK: variable 00010000 00010002 xz010003
    show("variable");
    #1 o.u = fill(2);
    ma = o.u.m;
    // CHECK-NEXT: struct 00010002 00010004 xz010005
    show("struct");
    c.u = fill(4);
    ma = c.u.m;
    // CHECK-NEXT: class 00010004 00010006 xz010007
    show("class");
    k = $urandom_range(3, 3);
    one = c.u.m[k];
    // CHECK-NEXT: element 0001000a xz01000b
    $display("element %h %h", one.a, one.b);
    q.push_back(fill(6));
    ma = q[0].m;
    // CHECK-NEXT: queue 00010006 00010008 xz010009
    show("queue");
    aa[1] = fill(8);
    ma = aa[1].m;
    // CHECK-NEXT: assoc 00010008 0001000a xz01000b
    show("assoc");
    ma = (sel ? u : q[0]).m;
    // CHECK-NEXT: conditional 00010006 00010008 xz010009
    show("conditional");
    t = beside(20);
    // CHECK-NEXT: tagged 20 21 22 29
    tags("tagged", t.s);
    c.t = t;
    s = c.t.s;
    // CHECK-NEXT: tagged class 20 21 22 29
    tags("tagged class", s);
    // CHECK-NEXT: 22 29
    $display("%0d %0d", c.t.s.i.n, c.t.s.i.w[k+6].a);
    i = c.t.s.i;
    // CHECK-NEXT: 22 29
    $display("%0d %0d", i.n, i.w[k+6].a);
    // CHECK-NEXT: 22 29
    $display("%0d %0d", inner(t).n, inner(t).w[k+6].a);
    tq.push_back(t);
    i = tq.pop_front().s.i;
    // CHECK-NEXT: 22 29
    $display("%0d %0d", i.n, i.w[k+6].a);
    p.n = 5;
    p.s = "hi";
    p.a[N-1] = 7;
    mb.put(p);
    mb.get(p2);
    // CHECK-NEXT: hi 5 7
    $display("%s %0d %0d", p2.s, p2.n, p2.a[N-1]);
    o2 = early(k);
    // CHECK-NEXT: 3 14
    $display("%0d %0d", o2.p, early(k + 1).p);
  end
endmodule
