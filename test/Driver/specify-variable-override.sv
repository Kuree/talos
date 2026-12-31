// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

module dut(input wire a, output logic y=0, q=0, r=0);
  always @(posedge a) begin
    y <= 1;
    q <= 1;
    r <= #5 1;
  end
  specify
    (a => y)=7;
    (a => q)=7;
    (a => r)=7;
  endspecify
endmodule
module top;
  bit a;
  wire y,q,r;
  dut u(a,y,q,r);
  initial begin
    #5 a=1;
    #2 force u.y=0;
    assign u.q=0;
    force u.r=0;
    #2 release u.y;
    deassign u.q;
    release u.r;
    #2 $display("%b%b%b",y,q,r);
    #2 $display("%b%b%b",y,q,r);
  end
endmodule

// CHECK: 000
// CHECK-NEXT: 001
