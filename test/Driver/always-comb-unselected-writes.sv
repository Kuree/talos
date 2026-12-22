// RUN: talos --execution-tier=native -O3 %s -o %t
// RUN: %t | FileCheck %s

// What only a method that does not run writes stays an input of always_comb,
// and what every method that may run writes is none (IEEE 1800-2023 9.2.2.2.1,
// 8.15, 18.6.2).
module top;
  int x, v, w, u, s, n, c, h, i, k, m;
  int y[8], r[8];
  // The object has the override, which updates nothing.
  interface class Function;
    pure virtual function int f(int x);
  endclass
  class Updates implements Function;
    virtual function int f(int x); v <= x + 1; return x; endfunction
  endclass
  class Leaves extends Updates;
    virtual function int f(int x); return x; endfunction
  endclass
  Leaves leaves = new;
  Function called = leaves;
  function automatic int read(); return v; endfunction
  function automatic int read_nested(); return read(); endfunction
  always_comb begin
    y[0] = read_nested() * 100;
    y[0] += called.f(x);
    r[0]++;
  end
  // Neither does the hook of a class that the object does not have.
  class Base;
    rand bit [3:0] q;
    function void pre_randomize(); endfunction
  endclass
  class Hook extends Base;
    function void pre_randomize(); w <= x + 1; endfunction
  endclass
  class Outer;
    rand Base inner = new;
    function void post_randomize(); endfunction
  endclass
  class InnerHook extends Base;
    function void post_randomize(); u <= 5; endfunction
  endclass
  Base base = new;
  Outer outer = new;
  always_comb begin
    y[1] = w * 100 + x;
    void'(base.randomize());
    r[1]++;
  end
  always_comb begin
    y[2] = u * 100 + x;
    void'(outer.randomize());
    r[2]++;
  end
  // Every implementation writes these, one of them through super.
  class Sets;
    virtual function int f(int x); s = x + 1; return x; endfunction
    virtual function int g(int x);
      if (n < 500) n <= n + 1;
      return x;
    endfunction
  endclass
  class SetsToo extends Sets;
    virtual function int f(int x); return super.f(x); endfunction
    virtual function int g(int x); return super.g(x); endfunction
  endclass
  SetsToo sets_too = new;
  Sets sets = sets_too;
  function automatic int call(int x); return sets.f(x); endfunction
  always_comb begin
    y[3] = s * 100 + call(x);
    r[3]++;
  end
  always_comb begin
    y[4] = n * 100 + sets.g(x);
    r[4]++;
  end
  // The process ignores the store of the method that runs, whatever others do.
  class Blocking;
    virtual function int f(int x);
      if (c < 500) c = c + 1;
      return x;
    endfunction
  endclass
  class Nonblocking extends Blocking;
    virtual function int f(int x); c <= c + 1; return x; endfunction
  endclass
  class Nothing extends Blocking;
    virtual function int f(int x); return x; endfunction
  endclass
  Blocking blocking = new;
  always_comb begin
    y[5] = c * 100 + blocking.f(x);
    r[5]++;
  end
  // So it does that of a hook when two calls share the randomize() code.
  class Shared;
    rand bit [3:0] q;
    function void pre_randomize(); if (h < 500) h = h + 1; endfunction
  endclass
  Shared shared = new, other = new;
  always_comb begin
    y[6] = h * 100 + x;
    void'(shared.randomize());
    r[6]++;
  end
  // A constructor that the class leaves implicit is one too.
  class Constructs;
    function new(); update(); endfunction
    virtual function void update(); i <= x + 1; endfunction
  endclass
  class Implicit extends Constructs;
    virtual function void update(); endfunction
  endclass
  always_comb begin
    automatic Implicit made = new;
    y[7] = i * 100 + x;
    r[7]++;
  end
  // The hooks of every class that the object may have write these.
  int z[2], q[2];
  class Hooks;
    rand bit [3:0] q;
    function void pre_randomize(); k = x + 1; endfunction
  endclass
  class HooksToo extends Hooks;
    function void pre_randomize(); super.pre_randomize(); endfunction
  endclass
  Hooks hooks = new;
  function automatic void randomize_hooks();
    void'(hooks.randomize());
  endfunction
  always_comb begin
    z[0] = k * 100 + x;
    randomize_hooks();
    q[0]++;
  end
  class Updating;
    rand bit [3:0] q;
    function void pre_randomize(); if (m < 500) m <= m + 1; endfunction
  endclass
  Updating updating = new;
  always_comb begin
    z[1] = m * 100 + x;
    void'(updating.randomize());
    q[1]++;
  end
  initial begin
    #1 x = 2;
    #1 v = 9;
    w = 9;
    u = 9;
    s = 9;
    i = 9;
    k = 9;
    // CHECK: 902 902 902
    #1 $display("%0d %0d %0d", y[0], y[1], y[2]);
    // CHECK-NEXT: 102 2 102 2
    $display("%0d %0d %0d %0d", y[3], r[3], y[4], r[4]);
    // CHECK-NEXT: 2 2
    $display("%0d %0d", r[5], r[6]);
    // CHECK-NEXT: 902 102 2 102 2
    $display("%0d %0d %0d %0d %0d", y[7], z[0], q[0], z[1], q[1]);
    void'(other.randomize());
    $finish(0);
  end
endmodule
