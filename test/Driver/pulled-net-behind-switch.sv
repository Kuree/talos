// IEEE 1800-2023 28.8, 6.6.5, 6.6.6: a pass switch joins a net to a tri0, tri1
// or supply net from the start of the simulation, also where nothing in the
// design ever changes a driver.
// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

module top;
  tri0 low;
  tri1 [3:0] high;
  supply1 power;
  wire a, b, c, far;
  wire [1:0] unjoined;
  tran (low, a);
  tran (high[2], b);
  tran (power, c);
  tran (c, far);
  tran (unjoined[0], unjoined[1]);
  initial #1 $display("%b %b %b %b %b", a, b, c, far, unjoined);
endmodule

// CHECK: 0 1 1 1 zz
