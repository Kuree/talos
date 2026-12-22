// RUN: talos -O2 --vpi=off %s -o %t
// RUN: %t | FileCheck %s

module top;
  bit a, b;
  wire [2:0] #5 bus;
  assign bus[2] = 1'b1;
  assign bus[1] = a;
  assign bus[0] = b;

  initial begin
    #2 a = 1;
    #4 $display("startup %b", bus);
    #2 $display("settled %b", bus);
    a = 0;
    #3 b = 1;
    #3 $display("first %b", bus);
    #3 $display("second %b", bus);
  end
endmodule

// CHECK: startup 1x0
// CHECK-NEXT: settled 110
// CHECK-NEXT: first 100
// CHECK-NEXT: second 101
