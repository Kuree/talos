// RUN: talos -O0 %s -o %t0
// RUN: %t0 | FileCheck %s
// RUN: talos -O3 %s -o %t3
// RUN: %t3 | FileCheck %s
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 18.5.8: a nested rand object reached at depth 2+ with no
// constraints or hooks of its own is still an active random object, so a
// parent global constraint binds its random fields alongside sibling derived
// objects.

module top;
  int base_val = 2;

  class leaf;
    rand bit [3:0] v;
  endclass

  class derived_leaf extends leaf;
    constraint dc { v == 7; }
  endclass

  class middle;
    rand leaf x, y;
    function new();
      derived_leaf d = new;
      y = d;
      x = new;
    endfunction
  endclass

  class holder;
    rand middle mid;
    rand bit [3:0] z;
    function new();
      mid = new;
    endfunction
    constraint c { z == base_val; mid.x.v == z - 1; }
  endclass

  holder h = new;
  int hits, ok;
  bit go, s;

  always_comb begin
    s = go;
    ok = h.randomize();
    hits++;
  end

  initial begin
    #1 base_val = 6;
    #1 go = 1;
    #1 $display("%0d %0d %0d %0d %0d %b", ok, hits, h.z, h.mid.x.v, h.mid.y.v, s);
  end
endmodule

// CHECK: 1 2 6 5 7 1
