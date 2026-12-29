// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// Only live constraints bind the argument bits (18.5.11, 18.5.12, 18.9).
module top;
  class Pair;
    rand bit [2:0] a;
    rand bit [1:0] b;
    rand bit y;
    bit en;
    function bit f(bit x, bit z); return x ^ z; endfunction
    constraint c {
      a[2] == 1;
      a[2] == a[1];
      if (en) { a[1] == a[0]; b inside {1, 2}; }
      y == f(a[0], b[1]);
    }
  endclass

  Pair p = new;
  int bad;
  initial begin
    p.en = 1;
    repeat (64)
      if (!p.randomize() || p.a != 7 || !(p.b inside {1, 2}) ||
          p.y != !p.b[1])
        bad++;
    $display("bad=%0d", bad);
    // CHECK: bad=0
  end
endmodule
