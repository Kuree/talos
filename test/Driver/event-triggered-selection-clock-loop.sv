// RUN: talos -O3 %s -o %t.exe && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=PLAN < %t.diag
// RUN: talos -O3 --vpi=full %s -o %t.full && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.full > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=PLAN < %t.diag
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Changing an array index on every edge must not renew an event subscription
// on every edge. A handle can also be rebound to an event that has already
// triggered in this time step (10.3, 15.5.3).

module sink(input bit p, output wire y);
  assign y = p;
endmodule

module top;
  event bank[2], a, b;
  bit clk;
  int count;
  always #4 clk = ~clk;
  always @(posedge clk) count <= count + 1;

  wire selected;
  sink s(bank[count[0]].triggered, selected);
  wire mixed = bank[0].triggered ^ count[0];

  initial begin
    bank[0] = a;
    bank[1] = b;
    #801 ->a;
    #0 $display("%0d %b%b", count, selected, mixed);
    #8 ->a;
    #0 $display("%0d %b%b", count, selected, mixed);
    bank[1] = a;
    #0 $display("%b%b", selected, mixed);
    #8 $strobe("%0d %b%b", count, selected, mixed);
    #800 $finish(0);
  end
endmodule

// CHECK: 100 11
// CHECK-NEXT: 101 00
// CHECK-NEXT: 10
// CHECK-NEXT: 102 00
// PLAN: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
