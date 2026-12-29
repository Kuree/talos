// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// Retained objects share one solve even across containers. No staged
// field is published on failure (IEEE 1800-2023 18.4, 18.5.8, 18.6.3).
module top;
  class Item;
    rand bit [7:0] v;
    bit [7:0] lo;
    constraint bounds { v >= lo; v < 5; }
  endclass
  class Batch;
    rand Item items[];
    rand Item more[$];
  endclass
  Batch b = new;
  Item x = new;
  Item y = new;
  bit [4:0] seen;
  int bad, first;
  initial begin
    x.lo = 2;
    y.lo = 4;
    b.items = '{null, x};
    b.more = '{x, y};
    repeat (64) begin
      if (!b.randomize() || x.v < 2 || x.v >= 5 || y.v != 4)
        bad++;
      seen[x.v] = 1;
    end
    x.v = 90;
    y.v = 91;
    y.lo = 5;
    if (b.randomize() || x.v != 90 || y.v != 91) bad++;
    y.bounds.constraint_mode(0);
    y.v.rand_mode(0);
    if (!b.randomize() || y.v != 91) bad++;
    b.srandom(42);
    if (!b.randomize()) bad++;
    first = x.v;
    b.more = '{y};
    b.srandom(42);
    if (!b.randomize() || x.v != first) bad++;
    $display("bad=%0d seen=%b", bad, seen);
    // CHECK: bad=0 seen=11100
  end
endmodule
