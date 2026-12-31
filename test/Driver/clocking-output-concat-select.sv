// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A clocking output can name a part of a modport concatenation or a select that
// reaches past the end of a signal. A drive of it, or of a part of it, writes
// the bits that exist (IEEE 1800-2023 11.5.1, 14.3, 14.16, 25.5.4).

interface Bus;
  logic [3:0] a = 0, b = 0;
  wire [3:0] m, n;
  modport drv(output .p({a, b}), .q({m, n}));
endinterface

module Drive(Bus.drv x, input logic clk);
  logic [7:0] v = 0;
  wire [7:0] w;
  logic [7:0] u = 0;
  clocking cb @(posedge clk);
    output s = x.p[5:2];
    output t = x.q[5:2];
    output over = x.q[9:7];
    output wide = v[9:0];
    output net = w[8:-1];
    output high = u[9:6];
  endclocking
  int i = 3;
  initial begin
    @(cb);
    cb.s <= 4'b1101;
    cb.t <= 4'b1001;
    cb.over <= 3'b101;
    cb.wide <= 10'h2a5;
    cb.net <= 10'h2a5;
    cb.high <= 4'b0110;
    @(cb);
    #1 $display("%b %b %b %b %b", x.p, x.q, v, w, u);
    cb.s[4:3] <= 2'b01;
    cb.t[i +: 2] <= 2'b11;
    cb.wide[9:6] <= 4'b0101;
    cb.net[i - 2 -: 2] <= 2'b01;
    cb.high[7] <= 0;
    @(cb);
    #1 $display("%b %b %b %b %b", x.p, x.q, v, w, u);
    $finish;
  end
endmodule

module top;
  logic clk = 0;
  always #5 clk = ~clk;
  Bus i();
  Drive drive(i, clk);
endmodule

// CHECK: 00110100 1z1001zz 10100101 01010010 10000000
// CHECK-NEXT: 00101100 1z1111zz 01100101 01010001 00000000
