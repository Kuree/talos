// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// A path to a different object cannot couple its argument to a.v[1].
// Only b.v[1] is an argument at that position (18.5.11).
module top;
  class Box;
    rand bit [1:0] v;
  endclass
  class Pair;
    rand Box a, b;
    rand bit y, z, w;
    function bit f(bit x); return x; endfunction
    constraint c {
      y == f(a.v[0]);
      z == f(b.v[1]);
      a.v[1] == w;
      w == 0;
      b.v[0] == b.v[1];
    }
  endclass
  Pair p = new;
  int bad;
  initial begin
    p.a = new;
    p.b = new;
    repeat (64)
      if (!p.randomize() || p.a.v[1] || p.w || p.y != p.a.v[0] ||
          p.b.v != {2{p.z}}) bad++;
    $display("bad=%0d", bad);
    // CHECK: bad=0
  end
endmodule
