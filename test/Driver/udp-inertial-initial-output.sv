// RUN: talos --two-state -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 29.7 and 28.16. Both the inertial comparison and
// publication of the falling edge must see the initial value of one.
primitive latch(q, d, en);
  output q;
  reg q;
  input d, en;
  initial q = 1;
  table
    ? 0 : ? : -;
    0 1 : ? : 0;
    1 1 : ? : 1;
  endtable
endprimitive

module top;
  bit d, en;
  wire q;
  latch #5 u(q, d, en);
  int falls;
  always @(negedge q) falls++;
  initial begin
    #1 $display("initial %b", q);
    #1 en = 1;
    #4 $display("pending %b", q);
    #2 $display("settled %b falls %0d", q, falls);
  end
endmodule
// CHECK: initial 1
// CHECK-NEXT: pending 1
// CHECK-NEXT: settled 0 falls 1
