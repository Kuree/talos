// RUN: talos -O2 --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// Each fall from Z would arrive at 10, except on later, where it is
// due at 5. Only a strictly earlier first event survives a new drive
// (IEEE 1800-2023, lrm-2023.txt:56476-56482).
module top;
  logic d = 0;
  wire #(1,10) fast;
  wire #(8,10) tied;
  wire #5 later;
  assign fast = d;
  assign tied = d;
  assign later = d;
  int falls = 0;
  always @(negedge tied) falls++;
  initial begin
    #2 d = 1;
    #4 $display("first %b%b%b", fast, tied, later);
    #5 $display("final %b%b%b falls=%0d", fast, tied, later, falls);
    $finish;
  end
endmodule

// CHECK: first 1z0
// CHECK-NEXT: final 111 falls=0
