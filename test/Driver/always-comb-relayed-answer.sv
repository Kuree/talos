// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s

// Two independent pulse groups each have an answer through a chain of
// processes. In either instance, q stays low and the relay sets g before
// valid. A read after observing valid must see g set (IEEE 1800-2023
// 4.6, 4.7), even if the first read preceded a handoff.
// CHECK: 0000
module unit_a(input bit s);
  bit pulse, x, q, t, g, valid, bad, seen;
  always_comb begin
    x = 0; if (s | g) x = 1;
    bad = q;
    if (valid) bad = ~g;
  end
  always_comb begin q = 0; if (~s & x) q = 1; end
  always @(posedge x) pulse = 1;
  always @(posedge pulse) t = 1;
  always_comb begin g = t; valid = t; end
  always @(posedge bad) seen = 1;
endmodule
module top;
  bit s;
  unit_a a(s), b(s);
  initial begin
    #1 s=1;
    #1 $display("%b%b%b%b",a.seen,a.bad,b.seen,b.bad);
    $finish(0);
  end
endmodule
