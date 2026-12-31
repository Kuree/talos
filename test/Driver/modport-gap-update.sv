// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Missing bits consume their positions in each assignment (11.5.1).
// A nonblocking write leaves the other bits as they are at update time (10.4.2).
interface Bus;
  logic [3:0] a = 3, b = 2;
  modport out(output .p({a[5:2], b[5:2]}));
endinterface
module Drive(Bus.out x);
  initial begin
    #1 x.p[5:0] = 6'b10_11_01;
    #1 x.p[5:0] <= 6'b01_00_10;
  end
endmodule
module top;
  Bus i();
  Drive drive(i);
  initial begin
    #2 $display("%h", {i.a, i.b});
    i.a[1:0] = 0;
    i.b[1:0] = 1;
    #1 $display("%h", {i.a, i.b});
  end
endmodule

// CHECK: b6
// CHECK-NEXT: 49
