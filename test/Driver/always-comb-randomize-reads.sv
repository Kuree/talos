// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// randomize() is a method call of an object, so what the constraints of the
// class read is no input of the always_comb that calls it, but what an inline
// constraint reads is, also where both read the same variable (IEEE 1800-2023
// 9.2.2.2.1, 18.7).
interface bus;
  logic [7:0] x = 0;
endinterface
module top;
  bus i0();
  virtual bus v = i0;
  bit [7:0] p = 0, y = 0, g = 0;
  wire [7:0] w = y + 1;
  bit [7:0] arr[4] = '{default: 0};
  int q[$] = '{1, 2};
  int runs[11], last[11], star;
  function automatic bit [7:0] f(); return g; endfunction
  class Class;
    rand bit [7:0] k;
    rand int n;
    virtual bus b;
    constraint c {
      k <= p + 100; k >= f() - f(); k < w + 100; n inside {q};
      k <= y + 100; k <= arr[1] + 100;
      k <= b.x + 100;
    }
    function new(); b = i0; endfunction
  endclass
  class Derived extends Class;
    rand bit [7:0] m[];
    constraint d { m.size() == 2; foreach (m[i]) m[i] == arr[i]; }
  endclass
  class Inner;
    rand bit [7:0] k;
    constraint c { k <= p + 100; }
  endclass
  class Outer;
    rand Inner inner = new;
    rand bit [7:0] h;
    constraint o { h == inner.k + arr[0]; }
  endclass
  Class c = new;
  Derived d = new;
  Outer o = new;
  Class either;
  initial either = d;
  // Only the class reads anything.
  always_comb begin void'(c.randomize()); runs[0]++; end
  always_comb if (either != null) begin void'(either.randomize()); runs[1]++; end
  always_comb begin void'(o.randomize()); runs[2]++; end
  always_latch begin void'(c.randomize()); runs[3]++; end
  always @* begin void'(c.randomize()); star++; end
  // The inline constraint reads one variable.
  always_comb begin void'(c.randomize() with { k == y; }); runs[4]++; end
  always_comb begin void'(c.randomize() with { k == f(); }); runs[5]++; end
  always_comb begin void'(c.randomize() with { k < w; }); runs[6]++; end
  always_comb begin void'(c.randomize() with { k == v.x; }); runs[7]++; end
  always_comb begin void'(c.randomize() with { n inside {q}; }); runs[8]++; end
  always_comb if (either != null) begin
    void'(either.randomize() with { k == arr[1]; });
    runs[9]++;
  end
  always_latch begin void'(c.randomize() with { if (y == 0) k == 1; }); runs[10]++; end
  task show(string what);
    #1 $write("%s:", what);
    foreach (runs[i]) $write(" %0d", runs[i] - last[i]);
    $display(" / %0d", star);
    last = runs;
  endtask
  initial begin
    // CHECK: start: 1 1 1 1 1 1 1 1 1 1 1 / 0
    show("start");
    p = 3;
    // CHECK-NEXT: p: 0 0 0 0 0 0 0 0 0 0 0 / 0
    show("p");
    y = 7;
    // CHECK-NEXT: y: 0 0 0 0 1 0 1 0 0 0 1 / 0
    show("y");
    g = 5;
    // CHECK-NEXT: g: 0 0 0 0 0 1 0 0 0 0 0 / 0
    show("g");
    i0.x = 4;
    // CHECK-NEXT: x: 0 0 0 0 0 0 0 1 0 0 0 / 0
    show("x");
    q.push_back(9);
    // CHECK-NEXT: q: 0 0 0 0 0 0 0 0 1 0 0 / 0
    show("q");
    arr[1] = 1;
    // CHECK-NEXT: arr: 0 0 0 0 0 0 0 0 0 1 0 / 0
    show("arr");
    $finish(0);
  end
endmodule
