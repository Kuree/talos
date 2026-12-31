// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Only the explicit fork child delays the join (9.6.1). A force installed
// during reevaluation survives deassign of its caller's target (4.9.2).
module top;
  int source = 1, other = 7, d, z;
  bit joined;

  function automatic int value();
    force z = other;
    return source;
  endfunction

  initial begin
    fork #1; join_none
    assign d = value();
    wait fork;
    joined = 1;
  end

  initial begin
    #2 $display("%0d %0d %0d", joined, d, z);
    source = 2;
    #1 $display("%0d %0d", d, z);
    deassign d;
    other = 8;
    #1 $display("%0d %0d", d, z);
    release z;
    // CHECK: 1 1 7
    // CHECK-NEXT: 2 7
    // CHECK-NEXT: 2 8
  end
endmodule
