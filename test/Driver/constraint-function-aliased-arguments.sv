// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// Both paths to the argument belong to its stage only while they name
// the same object (IEEE 1800-2023 18.5.8, 18.5.11).
module top;
  class I;
    rand int v;
  endclass
  class C;
    bit on = 1;
    rand I p, q;
    rand int k;
    function int f(int v);
      return v + 4;
    endfunction
    constraint c { p.v inside {[1:3]}; q.v == 2; if (on) k == f(p.v); }
  endclass
  class Slice;
    rand I p, q;
    rand int k;
    function int f(int v);
      return v;
    endfunction
    constraint c { q.v[1:0] == 2; k == f(p.v[1:0]); }
  endclass
  Slice s = new;
  C c = new;
  int bad;
  bit [3:0] seen;
  initial begin
    c.p = new;
    c.q = c.p;
    repeat (32)
      if (!c.randomize() || c.p.v != 2 || c.k != 6) bad++;
    c.q = new;
    repeat (64) begin
      if (!c.randomize() || c.p.v < 1 || c.p.v > 3 ||
          c.q.v != 2 || c.k != c.p.v + 4) bad++;
      seen[c.p.v] = 1;
    end
    c.on = 0;
    if (!c.randomize() with { k == 0; } || c.k != 0) bad++;
    s.p = new;
    s.q = s.p;
    repeat (32)
      if (!s.randomize() || s.k != 2 || s.p.v[1:0] != 2) bad++;
    $display("bad=%0d seen=%b", bad, seen);
    // CHECK: bad=0 seen=1110
  end
endmodule
