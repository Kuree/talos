// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A force follows the triggered state through the end of the step (10.6,
// 15.5.3).
module top;
  event e;
  int d, calls;
  function automatic int fired();
    calls++;
    return e.triggered;
  endfunction

  initial begin
    force d = fired();
    #1 $display("start %0d %0d", d, calls);
    // CHECK: start 0 1
    -> e;
    #0 $display("fire %0d %0d", d, calls);
    // CHECK-NEXT: fire 1 2
    #1 #0 $display("expire %0d %0d", d, calls);
    // CHECK-NEXT: expire 0 3
  end
endmodule
