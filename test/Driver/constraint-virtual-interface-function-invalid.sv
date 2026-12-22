// RUN: not talos %s -o %t 2>&1 | FileCheck %s

// A function in a constraint keeps no state and has no side effects (IEEE
// 1800-2023 18.5.11). The result of a static function that is read, or left
// without a value, keeps the one of the call before.

interface ifc;
  int m = 3;
  function int adds(int x);
    adds = adds + x;
  endfunction
  function int some(int x);
    if (x > 0) some = m;
  endfunction
  function int compound(int x);
    compound += x;
  endfunction
  function int local_state(int x);
    static int y;
    y = y + x;
    return y;
  endfunction
  function automatic int writes(int x);
    m = x;
    return x;
  endfunction
endinterface

module top;
  ifc i0 ();
  class C0;
    rand int k;
    virtual ifc b;
    // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: constraint helper call requires a checked side-effect-free body
    constraint c { k == b.adds(1); }
  endclass
  class C1;
    rand int k;
    virtual ifc b;
    // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: constraint helper call requires a checked side-effect-free body
    constraint c { k == b.some(1); }
  endclass
  class C2;
    rand int k;
    virtual ifc b;
    // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: constraint helper call requires a checked side-effect-free body
    constraint c { k == b.compound(1); }
  endclass
  class C3;
    rand int k;
    virtual ifc b;
    // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: constraint helper call requires a checked side-effect-free body
    constraint c { k == b.local_state(1); }
  endclass
  class C4;
    rand int k;
    virtual ifc b;
    // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: constraint helper call requires a checked side-effect-free body
    constraint c { k == b.writes(1); }
  endclass
  C0 c0 = new;
  C1 c1 = new;
  C2 c2 = new;
  C3 c3 = new;
  C4 c4 = new;
  initial begin
    c0.b = i0;
    void'(c0.randomize());
    c1.b = i0;
    void'(c1.randomize());
    c2.b = i0;
    void'(c2.randomize());
    c3.b = i0;
    void'(c3.randomize());
    c4.b = i0;
    void'(c4.randomize());
  end
endmodule
