// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Static initialization precedes the initial blocks (10.5). The first
// input drive is Z to 0. A second writer preserves the first deadline.
module dut(input wire a, output logic y, q=0, r);
  initial y=0;
  initial #1 y=0;
  initial r=0;
  specify
    (a=>y)=7;
    (a=>q)=7;
    (posedge a=>(r:a))=7;
  endspecify
endmodule
module top;
  wire y,q,r;
  dut u(1'b0,y,q,r);
  initial begin
    #2 $display("%b%b%b",y,q,r);
    #5 $strobe("%b%b%b",y,q,r);
  end
endmodule

// CHECK: x00
// CHECK-NEXT: 000
