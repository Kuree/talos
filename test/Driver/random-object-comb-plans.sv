// RUN: talos -O0 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 18.5.8. The method body adds no inputs to
// always_comb. The block's read of x remains visible when the plan is outlined.
// SIM: simulation.call @{{.*}}.$randomize.
// CHECK: seen 9 2 6

module top;
  int x = 1, limit = 3, seen, runs;
  class Item;
    rand bit [3:0] v;
    constraint c { v == limit; }
  endclass
  class Child extends Item;
    rand bit a;
  endclass
  class Holder;
    rand Item i, other;
    function new(); Child c = new; i = c; endfunction
  endclass
  Holder h = new;
  always_comb begin
    seen = x;
    void'(h.randomize());
    runs++;
  end
  initial begin
    #1 limit = 6;
    #1 x = 9;
    #1 $display("seen %0d %0d %0d", seen, runs, h.i.v);
  end
endmodule
