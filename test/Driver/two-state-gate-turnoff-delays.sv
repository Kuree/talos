// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 %s -o %t && %t | FileCheck %s --check-prefix=FOUR

// Under --two-state, delayed bufif/notif gates, delayed continuous assigns,
// and specify module paths select their rise, fall, and turn-off delays from
// the 4-state transition before releasing to 0, with no spurious edges during
// pulses shorter than the turn-off delay (IEEE 1800-2023 10.3.3, 28.16
// Table 28-9, 30.5.1 Table 30-2).

`timescale 1ns/1ns

module path_src(input wire e, output wire y);
  assign y = e ? 1'b1 : 1'bz;
  specify
    (e *> y) = (2, 3, 6);
  endspecify
endmodule

module top;
  bit en = 1, pe = 1, spe = 0;
  wire a, b, c, pa, pb, pw;
  tri1 t;
  bufif1 #(1, 2, 6) g(a, 1'b1, en);
  notif1 #(1, 2, 6) n(b, 1'b0, en);
  assign #(1, 2, 6) c = en ? 1'b1 : 1'bz;
  bufif1 #(1, 2, 6) h(t, 1'b0, en);

  bufif1 #(1, 2, 6) pg(pa, 1'b1, pe);
  notif1 #(1, 2, 6) pn(pb, 1'b0, pe);
  int ea = 0, eb = 0;
  always @(pa) if ($time > 8) ea++;
  always @(pb) if ($time > 8) eb++;

  path_src src(spe, pw);
  wire #2 wn;
  assign wn = spe ? 1'b1 : 1'bz;

  initial begin
    #10 $display("off1 %b%b%b %b", a, b, c, t);
    // TWO: off1 111 0
    // FOUR: off1 111 0
    en = 0; pe = 0; spe = 1;
    #1 $display("path1 %b %b", pw, wn);
    // TWO: path1 0 0
    // FOUR: path1 z z
    #2 $display("off2 %b%b%b %b path2 %b %b", a, b, c, t, pw, wn);
    // TWO: off2 111 0 path2 1 1
    // FOUR: off2 111 0 path2 1 1
    #1 pe = 1;
    #3 $display("off3 %b%b%b %b", a, b, c, t);
    // TWO: off3 000 1
    // FOUR: off3 zzz 1
    #3 spe = 0;
    #4 $display("path3 %b %b", pw, wn);
    // TWO: path3 1 0
    // FOUR: path3 1 z
    #3 $display("path4 %b %b pulse %b%b %0d %0d", pw, wn, pa, pb, ea, eb);
    // TWO: path4 0 0 pulse 11 0 0
    // FOUR: path4 z z pulse 11 0 0
  end
endmodule
