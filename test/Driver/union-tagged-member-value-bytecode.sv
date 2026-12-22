// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A union value, not only a union variable, gives the parts of a struct member
// that holds a tagged union as they were written (IEEE 1800-2023 7.3, 6.11.2).

module t;
  typedef union tagged {
    void N;
    int A;
    logic [31:0] L;
  } tag_t;
  typedef struct {
    int n;
    logic l;
  } inner_t;
  typedef struct {
    int a;
    tag_t t;
    inner_t i;
    byte e[2];
  } struct_t;
  typedef union {
    logic [299:0] raw;
    struct_t s;
    int k;
  } union_t;
  class holder;
    union_t u;
    function union_t get();
      return u;
    endfunction
  endclass
  union_t g, h, q[$];
  struct_t s;
  holder c;
  bit f;

  function automatic union_t make(int v);
    union_t x;
    x.raw = 'z;
    x.s.a = v;
    x.s.t = tagged A (v + 1);
    x.s.i.n = v + 2;
    x.s.e[1] = 8'(v + 3);
    return x;
  endfunction
  function automatic struct_t member(union_t x);
    return x.s;
  endfunction
  function automatic inner_t inner(union_t x);
    return x.s.i;
  endfunction
  function automatic void show(struct_t v);
    if (v.t matches tagged A .p)
      $display("%0d %0d %0d %0d", v.a, p, v.i.n, v.e[1]);
  endfunction

  initial begin
    // CHECK: 6 7 8 9
    show(make(6).s);
    // CHECK-NEXT: 10 12
    $display("%0d %0d", make(10).s.a, make(10).s.i.n);
    s = make(20).s;
    // CHECK-NEXT: 20 21 22 23
    show(s);
    g = make(30);
    h = make(40);
    // CHECK-NEXT: 30 31 32 33
    show(member(g));
    // CHECK-NEXT: 30 32
    $display("%0d %0d", member(g).a, inner(g).n);
    #1 f = 1;
    // CHECK-NEXT: 30 31 32 33
    show((f ? g : h).s);
    c = new;
    c.u = h;
    // CHECK-NEXT: 40 41 42 43
    show(c.get().s);
    q.push_back(g);
    // CHECK-NEXT: 30 31 32 33
    show(q.pop_front().s);
    // A member without a tag still reads X as 0.
    g.raw = 'x;
    q.push_back(g);
    // CHECK-NEXT: 0
    $display("%0d", q.pop_front().k);
  end
endmodule
