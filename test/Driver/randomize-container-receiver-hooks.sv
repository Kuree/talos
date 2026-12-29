// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The receiver runs its hooks once for the whole array. A failing element
// prevents publication and the post hook (IEEE 1800-2023 18.6.2, 18.6.3).
module top;
  class Item;
    rand int x;
    int goal;
    constraint c { x == goal; x >= 0; }
  endclass
  class Box;
    rand Item items[];
    int starts, finishes, total;
    function void pre_randomize();
      starts++;
      items[0].goal = starts;
    endfunction
    function void post_randomize();
      finishes++;
      total = items[0].x + items[1].x;
    endfunction
  endclass
  Box b = new;
  int ok;
  initial begin
    b.items = new[2];
    foreach (b.items[i]) b.items[i] = new;
    b.items[1].goal = 4;
    ok = b.randomize();
    $display("ok=%0d hooks=%0d/%0d sum=%0d", ok, b.starts, b.finishes, b.total);
    // CHECK: ok=1 hooks=1/1 sum=5
    b.items[1].goal = -1;
    ok = b.randomize();
    $display("ok=%0d hooks=%0d/%0d x=%0d,%0d", ok, b.starts, b.finishes,
             b.items[0].x, b.items[1].x);
    // CHECK-NEXT: ok=0 hooks=2/1 x=1,4
  end
endmodule
