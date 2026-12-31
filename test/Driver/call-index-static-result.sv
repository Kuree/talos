// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Only the first function assigns its result on both branches (13.4.2).
// The implicit sensitivity includes only bit 1 (9.2.2.2.1, 11.5.3).
module top;
  function int index_of(int n);
    if (n > 0) index_of = n;
    else index_of = 0;
  endfunction
  function int held(int n);
    if (n > 0) held = n;
  endfunction

  // Copying the input is an observable effect (13.5.1).
  function int visible(input int n);
    visible = n;
  endfunction

  bit [3:0] a;
  bit selected;
  bit y, tick;
  int hits;
  always_comb begin
    y = a[index_of(1)];
    hits++;
  end
  wire z = tick ^ a[held(0)];
  initial begin
    #1 $display("%b %0d %b", y, hits, z);
    a[0] = 1;
    #1 $display("%b %0d %b", y, hits, z);
    void'(held(1));
    a = 2;
    tick = 1;
    #1 $display("%b %0d %b", y, hits, z);
    selected = a[visible(1)];
    $display("input %b %0d", selected, visible.n);
    // CHECK: 0 1 0
    // CHECK-NEXT: 0 1 1
    // CHECK-NEXT: 1 2 0
    // CHECK-NEXT: input 1 1
  end
endmodule
