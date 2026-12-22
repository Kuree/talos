// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An always_comb waits for what it reads itself and what the functions that it
// calls read (IEEE 1800-2023 9.2.2.2.1). The expressions of a covergroup that
// it samples are not among them, but the arguments of sample() are, and nor is
// what a class constraint reads when a called function calls randomize().
interface ifc;
  int x = 0, z = 0;
  function automatic int least();
    return z;
  endfunction
endinterface

module top;
  int direct, called, element[4], argument, x;
  int runs[4], start[4];
  ifc i0 ();
  function automatic int f();
    return called;
  endfunction
  function automatic int g();
    return element[2];
  endfunction
  covergroup names;
    coverpoint direct;
  endgroup
  covergroup calls;
    coverpoint f();
    coverpoint g();
  endgroup
  covergroup takes with function sample(int value);
    coverpoint value;
  endgroup
  class C;
    rand int k;
    virtual ifc b = i0;
    constraint c { k >= b.x; k < b.x + 4; k >= b.least(); }
  endclass
  names n = new;
  calls c = new;
  takes t = new;
  C o = new;
  int y[4];
  function void through();
    c.sample();
  endfunction
  function automatic int randomized();
    return o.randomize();
  endfunction
  always_comb begin
    n.sample();
    c.sample();
    y[0] = x;
    runs[0]++;
  end
  always_comb begin
    through();
    y[1] = x;
    runs[1]++;
  end
  always_comb begin
    t.sample(argument);
    y[2] = x;
    runs[2]++;
  end
  always_comb begin
    y[3] = randomized() + x;
    runs[3]++;
  end

  task show(string change);
    #1 $write("%s:", change);
    foreach (runs[i])
      $write(" %0d", runs[i] - start[i]);
    $display;
  endtask

  initial begin
    #1 start = runs;
    // CHECK: direct: 0 0 0 0
    direct = 1; show("direct");
    // CHECK-NEXT: called: 0 0 0 0
    called = 1; show("called");
    // CHECK-NEXT: element: 0 0 0 0
    element[2] = 1; show("element");
    // CHECK-NEXT: i0.x: 0 0 0 0
    i0.x = 5; show("i0.x");
    // CHECK-NEXT: i0.z: 0 0 0 0
    i0.z = 4; show("i0.z");
    // CHECK-NEXT: argument: 0 0 1 0
    argument = 1; show("argument");
    // CHECK-NEXT: x: 1 1 2 1
    x = 1; show("x");
    $finish(0);
  end
endmodule
