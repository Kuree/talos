// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

module dut(input wire a, output bit q,r,s);
  always @(posedge a) begin
    q <= 1;
    r <= #4 1;
    s <= #3 1;
    s <= #3 0;
  end
  specify
    (posedge a => (q:a)) = 4;
    (posedge a => (r:a)) = 2;
    (posedge a => (s:a)) = 2;
  endspecify
endmodule

module top;
  bit a, seen;
  wire q,r,s;
  dut u(a,q,r,s);
  always @(posedge u.s) seen=1;
  initial begin
    #1 a=1;
    #4;
    #0 $display("%b%b %b%b", $sampled(q), $sampled(r), q, r);
    $strobe("%b%b %b%b", q, r, seen, s);
  end
endmodule

// CHECK: 00 10
// CHECK-NEXT: 11 10
