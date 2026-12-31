// RUN: talos %s -o %t && %t | FileCheck %s
// RUN: talos --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO

// 6.3.1, 6.11.2, 11.2.1, 11.5.3. A proof matches what the running design
// computes: four-state evaluates `1'bx === 1'b0` to 0 and two-state to 1.
module top;
  function bit [1:0] ix(int n);
    ix[1] = 0;
    ix[0] = (1'bx === 1'b0) && n[0];
  endfunction
  bit [1:0] d = 2;
  int k = 1;
  initial $display("%b %b %b", d[1'bx === 1'b0], d[ix(1)], d[ix(k)]);
endmodule
// CHECK: 0 0 0
// TWO: 1 1 1
