// RUN: talos -O3 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: always_comb is not sensitive to what it, or a
// function it calls, also writes. The nonblocking update of a class property
// that the block makes itself does not wake it, whatever handle names the
// object and wherever the assignment is, but it runs again when another
// process changes the property or the same property of another object.
module top;
  typedef struct { int k; string s; } rec_t;
  class N;
    rec_t r;
    int f[2], v;
    bit [7:0] b;
    virtual function void bump(); endfunction
    function int same(int arg); v <= arg; return arg; endfunction
  endclass
  class D extends N;
    virtual function void bump(); v <= v + 1; endfunction
  endclass
  D d = new, e = new;
  N n = d, alias_e = e, from = new, to = new;
  int a, part, called, tasks, x, y, passed;
  function automatic void up(); n.bump(); endfunction
  task automatic step(); e.v <= e.v + 1; endtask

  always_comb begin
    d.r.s <= {d.r.s, "a"};
    {d.b[1:0], n.f[0]} <= d.b + d.f[0] + d.f[1] + a;
    part++;
    if (part > 20) $finish(0);
  end
  always_comb begin
    up();
    x = d.v + a;
    called++;
    if (called > 20) $finish(0);
  end
  always_comb begin
    step();
    alias_e.f[0] <= e.f[0] + e.v + a;
    tasks++;
    if (tasks > 20) $finish(0);
  end
  // The argument is a property of another object than the one written.
  always_comb begin
    y = to.same(from.v);
    passed++;
  end
  initial begin
    #1 a = 5;
    #1 $display("ran %0d %0d %0d: %s %0d %0d %0d %0d", part, called, tasks,
                d.r.s, d.f[0], d.v, e.v, e.f[0]);
    from.v = 7;
    d.f[1] = 2;
    #1 $display("passed %0d %0d %0d, ran %0d", y, to.v, passed, part);
    d.v <= 40;
    #1 $display("ran %0d: %0d %0d", called, x, d.v);
    $finish(0);
  end
endmodule

// CHECK: ran 2 2 2: aa 5 2 2 6
// CHECK-NEXT: passed 7 7 2, ran 3
// CHECK-NEXT: ran 3: 45 41
