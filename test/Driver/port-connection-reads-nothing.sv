// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 10.3.2, 23.3.3: the connection of an input port is a
// continuous assignment. One that depends on nothing that changes, as $time
// does not wake it, is evaluated once.

module child(input wire [7:0] net, input var int variable, input real number);
  initial #2 $display("%0d %0d %0.1f", net, variable, number);
  // CHECK: 3 7 1.5
endmodule

module top;
  child u(8'($time + 3), $time + 7, $realtime + 1.5);
endmodule
