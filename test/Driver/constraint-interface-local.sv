// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A static function can overwrite a local on every call (18.5.11).
interface counter;
  int base;
  function int count(logic [7:0] x);
    int result;
    result = base;
    for (int i = 0; i < 8; i++) result += x[i];
    return result;
  endfunction
endinterface

module top;
  counter a(), b();
  class C;
    virtual counter v;
    rand bit [7:0] x;
    rand int y;
    constraint c { x inside {[0:7]}; y == v.count(x); }
  endclass
  C c = new;
  int bad;
  initial begin
    a.base = 1;
    b.base = 8;
    for (int i = 0; i < 64; i++) begin
      if (i % 2) c.v = a;
      else c.v = b;
      if (!c.randomize() || c.x > 7 ||
          c.y != (i % 2 ? 1 : 8) + $countones(c.x)) bad++;
    end
    $display("bad=%0d", bad);
    // CHECK: bad=0
  end
endmodule
