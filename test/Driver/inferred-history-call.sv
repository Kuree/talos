// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Both calls depend on the history of the variable read inside leaf,
// including the call with no executable path (9.2.2.2.1, 16.9.3).
module top;
  bit clk, a;
  default clocking cb @(posedge clk); endclocking
  function automatic bit leaf(); return a; endfunction
  function automatic bit read(); return leaf(); endfunction

  int last, runs, dropped;
  bit old;
  // NAMES: always_latch {history top.a}
  always_latch begin
    if (0) $display($past(read()));
    dropped = $time;
  end
  // NAMES-NEXT: always_comb {history top.a}
  always_comb begin
    last = $time;
    old = $past(read());
    ++runs;
  end
  initial begin
    #1 a = 1;
    #1 #0 $display("%0d %0d %0d %b", dropped, runs, last, old);
    #1 clk = 1;
    #1 #0 $display("%0d %0d %0d %b", dropped, runs, last, old);
    #1 a = 0; clk = 0;
    #1 #0 $display("%0d %0d %0d %b", dropped, runs, last, old);
    #1 clk = 1;
    #1 #0 $display("%0d %0d %0d %b", dropped, runs, last, old);
    $finish(0);
  end
endmodule
// CHECK: 0 1 0 0
// CHECK-NEXT: 4 2 4 1
// CHECK-NEXT: 4 2 4 1
// CHECK-NEXT: 8 3 8 0
