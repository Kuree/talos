// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A ref port can name a union with 4-state members inside another: the port's
// own type shows the X and Z bits under its 2-state member (IEEE 1800-2023
// 6.11.2, 7.3).
package types;
  typedef union { logic [31:0] w; int i; } inner_t;
endpackage
module child(ref types::inner_t port);
  initial begin
    // CHECK: 00000000
    #1 $display("%h", port.i);
    #1 port.i = 7;
  end
endmodule
module top;
  union { logic [63:0] w; types::inner_t inner; } outer;
  child c(outer.inner);
  initial begin
    outer.w = 'z;
    // CHECK-NEXT: zzzzzzzz00000007
    #3 $display("%h", outer.w);
  end
endmodule
