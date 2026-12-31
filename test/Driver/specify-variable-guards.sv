// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Simple guards use the value at the update. Edge guards use the value
// at the input transition (30.4.4.3). The default applies per pair.
module dut(input wire a,b,g, output logic y=0,q=0,r=0);
  always @(posedge a) begin y<=#2 1; q<=#2 1; r<=#2 1; end
  specify
    if (g) (a,b *> y)=7;
    ifnone (a => y)=2;
    if (g) (posedge a => (q:a))=7;
    if (!g) (posedge a => (r:a))=7;
  endspecify
endmodule
module top;
  bit a,b,g;
  wire y,q,r;
  dut u(a,b,g,y,q,r);
  initial begin
    #5 a=1;
    #1 g=1;
    #2 $display("%b%b%b",y,q,r);
    #5 $display("%b%b%b",y,q,r);
  end
endmodule

// CHECK: 010
// CHECK-NEXT: 111
