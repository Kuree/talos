// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// A supply net dominates only the bits statically connected to it
// (IEEE 1800-2023 6.6.4, 23.3.3.7). The sibling plain-wire bit keeps its
// mixed-strength high-z mask under --two-state.

module child(inout wire [1:0] p, input bit e);
  assign p = e ? 2'b00 : 2'bzz;
  assign (weak0, weak1) p = 2'b11;
endmodule

module top;
  bit e = 0;
  supply1 s;
  wire a;
  wire [1:0] control;
  child m({s, a}, e);
  child n(control, e);
  initial begin
    repeat (3) begin
      #1 $display("%b%b %b", s, a, control);
      e = !e;
    end
  end
endmodule
// CHECK: 11 11
// CHECK-NEXT: 10 00
// CHECK-NEXT: 11 11
