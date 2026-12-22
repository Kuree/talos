// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A net has the value of its drivers (IEEE 1800-2023 6.7.1), and a delayed
// driver, or the driver of a delayed net, has an unknown output until its first
// update. A net part without a driver is z, and the unknown start value is no
// change for a process to see.
module top;
  bit source = 1, enable;
  int changes;
  wire #5 initialized = source;
  wire #5 netDelay;
  wire assigned, gate, buffered, stronger;
  wire [7:0] part;
  assign netDelay = source;
  assign #5 assigned = source;
  assign #5 part[3:0] = {4{source}};
  buf #5 (gate, source);
  bufif1 #5 (buffered, source, enable);
  assign (weak0, weak1) #5 stronger = source;
  assign stronger = 0;
  always @(netDelay or assigned) changes++;
  initial begin
    // CHECK: x x x x x 0 zzzzxxxx 0
    #1 $display("%b %b %b %b %b %b %b %0d", initialized, netDelay, assigned,
                gate, buffered, stronger, part, changes);
    // CHECK-NEXT: 1 1 1 1 z 0 zzzz1111 1
    #5 $display("%b %b %b %b %b %b %b %0d", initialized, netDelay, assigned,
                gate, buffered, stronger, part, changes);
  end
endmodule
