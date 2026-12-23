// RUN: talos -O3 --execution-tier=native %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 28.3.6: a terminal of one bit goes to every instance of an
// array, and a vector gives one bit to each, the least significant one to the
// instance of the right-hand index, whatever the direction of the range is
// and however the vector is spelled.
module top;
  logic on = 1;
  logic one = 1;
  bit [1:0] two_state = 2'b10;
  logic [0:1] ascending = 2'b10;
  wire [1:0] both = 2'b11, low = 2'b01;
  wire [1:0] a, b, c, d, e, f, g, h, i, j;
  wire x, y;

  // One control bit for each instance.
  tranif1 concat[1:0](a, both, {on, 1'b0});
  tranif0 concat0[1:0](b, both, {on, 1'b0});
  rtranif1 literal[1:0](c, both, 2'b01);
  tranif1 converted[1:0](d, both, two_state);
  tranif1 inverted[1:0](e, both, ~{on, 1'b0});
  tranif1 #1 delayed[1:0](f, both, {on, 1'b0});
  tranif1 reversed[1:0](g, both, ascending);

  // One control for all, which may change.
  tranif1 shared[1:0](h, both, one);

  // The right-hand index is the highest one.
  tran up[0:1](i, low);
  tranif1 up1[0:1](j, both, 2'b01);
  tran ends[0:1]({x, y}, low);

  initial begin
    #2 $display("%b %b %b %b %b %b %b", a, b, c, d, e, f, g);
    $display("%b %b %b %b%b", h, i, j, x, y);
    on = 0;
    one = 0;
    two_state = 2'b01;
    ascending = 2'b01;
    #2 $display("%b %b %b %b %b %b %b", a, b, c, d, e, f, g);
    $display("%b %b %b %b%b", h, i, j, x, y);
  end
endmodule

// CHECK: 1z z1 z1 1z z1 1z 1z
// CHECK-NEXT: 11 01 z1 01
// CHECK-NEXT: zz 11 z1 z1 11 zz z1
// CHECK-NEXT: zz 01 z1 01
