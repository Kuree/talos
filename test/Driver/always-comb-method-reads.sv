// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// always_comb is sensitive to what it and the functions it calls read, by the
// longest static prefix of each select, but method calls of class objects add
// nothing: neither what a method reads that such a function calls, nor what
// the constraints of its class read (IEEE 1800-2023 9.2.2.2.1, 11.5.3). An
// inline constraint is read by the call of randomize() itself (18.7).
module top;
  int p, y, arr[4];
  int runs[8];
  class A;
    rand int k;
    constraint c { k >= p - 5; }
    function int rd(); return p; endfunction
  endclass
  A a = new;
  function int viaMethod(); return a.rd(); endfunction
  function int nested(); return viaMethod() + y; endfunction
  function int both(); return a.rd() + p; endfunction
  function int viaClass(); return a.randomize(); endfunction
  function int viaInline(); return a.randomize() with { k == y; }; endfunction
  always_comb begin void'(viaMethod()); runs[0]++; end
  always_comb begin void'(nested()); runs[1]++; end
  always_comb begin void'(both()); runs[2]++; end
  always_comb begin void'(viaClass()); runs[3]++; end
  always_comb begin void'(viaInline()); runs[4]++; end
  always_comb begin void'(a.randomize() with { k == arr[2]; }); runs[5]++; end
  initial begin
    // CHECK: 1 1 1 1 1 1
    #1 show();
    p = 1;
    // CHECK-NEXT: 1 1 2 1 1 1
    #1 show();
    y = 1;
    // CHECK-NEXT: 1 2 2 1 2 1
    #1 show();
    arr[1] = 1;
    // CHECK-NEXT: 1 2 2 1 2 1
    #1 show();
    arr[2] = 1;
    // CHECK-NEXT: 1 2 2 1 2 2
    #1 show();
    $finish(0);
  end
  function void show();
    $display("%0d %0d %0d %0d %0d %0d", runs[0], runs[1], runs[2], runs[3],
             runs[4], runs[5]);
  endfunction
endmodule
