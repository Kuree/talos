// RUN: talos -O0 %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s --check-prefix=FOUR

// Only a[3:2] contributes to the wait (9.2.2.2.1, 11.5.1).
interface Bus;
  logic [3:0] a = 0, b = 0;
  modport rd(input .p({a, b}));
endinterface
module Read(Bus.rd x);
  logic [3:0] part;
  always_comb begin
    part = x.p[9:6];
    if ($time) $display("wake %0t %b", $time, part);
  end
endmodule
module top;
  Bus i();
  Read r(i);
  initial begin
    #1 i.b = 1;
    #1 i.a = 1;
    #1 i.a = 9;
    #1 i.b = 3;
    #1 i.a = 13;
    #1;
  end
endmodule

// FOUR-NOT: wake
// FOUR: wake 3 xx10
// FOUR-NEXT: wake 5 xx11
// FOUR-NOT: wake
// TWO-NOT: wake
// TWO: wake 3 0010
// TWO-NEXT: wake 5 0011
// TWO-NOT: wake
