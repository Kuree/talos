// RUN: talos -O3 %s -o %t.exe && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=PLAN < %t.diag
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Trigger a member before the end of the array and bind another to an
// already triggered event. The selection changes on every clock edge
// without renewing the subscriptions (10.3, 15.5.3).
module top;
  bit clk;
  int q;
  event bank[32], a;
  function automatic bit pass(input bit x);
    return x;
  endfunction
  wire selected = pass(bank[q%32].triggered);
  wire fixed = bank[4].triggered ^ q[0];
  always #4 clk = ~clk;
  always @(posedge clk) q <= q+1;
  initial begin
    #33 ->bank[4];
    #0 $display("%0d %b%b", q, selected, fixed);
    #8 ->a;
    bank[5] = a;
    #0 $display("%0d %b%b", q, selected, fixed);
    #8 $display("%0d %b%b", q, selected, fixed);
    #800 $finish(0);
  end
endmodule

// CHECK: 4 11
// CHECK-NEXT: 5 11
// CHECK-NEXT: 6 00
// PLAN: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
