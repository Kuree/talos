// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 %s -o %t && %t | FileCheck %s --check-prefix=FOUR

// Bits of a single vector or port that meet through a switch or repeated port
// connection keep exact high-z masks under --two-state (IEEE 1800-2023 6.6.1,
// 23.3.3.7, 28.8).

module drivers(inout wand [1:0] w, input bit en);
  assign w = en ? 2'b1z : 2'bz1;
endmodule

module top;
  bit en = 0;
  wire [1:0] s, u, m;
  tranif1 t(s[0], s[1], en);
  assign s = 2'b1z;
  tran t0(u[0], u[1]);
  assign u = 2'b1z;
  nmos nm(m[0], m[1], en);
  assign m = 2'b1z;

  wand b;
  drivers d({b, b}, en);

  initial begin
    #1 $display("%b %b %b %b", s, u, m, b);
    // TWO: 10 11 10 1
    // FOUR: 1z 11 1z 1
    en = 1;
    #1 $display("%b %b %b %b", s, u, m, b);
    // TWO: 11 11 11 1
    // FOUR: 11 11 11 1
    en = 0;
    #1 $display("%b %b %b %b", s, u, m, b);
    // TWO: 10 11 10 1
    // FOUR: 1z 11 1z 1
  end
endmodule
