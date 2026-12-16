// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.11: a ##0 after the clocking block event of the current
// time step continues at once, also after a #0; ##1 waits for the next
// clocking event. The clock is a periodic generator reaching the block
// through a port, beside another port whose process stays suspended.

module m (input bit c, input bit e);
  default clocking cb @(posedge c);
  endclocking
  string s;
  initial begin
    @(posedge c);
    ##0;
    s = {s, $sformatf(" a%0t", $time)};
    ##0;
    s = {s, $sformatf(" b%0t", $time)};
    #2 ##1;
    s = {s, $sformatf(" c%0t", $time)};
    ##0;
    s = {s, $sformatf(" d%0t", $time)};
    #0 ##0;
    s = {s, $sformatf(" e%0t", $time)};
    ##2;
    s = {s, $sformatf(" f%0t", $time)};
  end
  final $display("%m%s", s);
endmodule

module top;
  bit c, e;
  m b(c, e);
  always #5 c = ~c;
  initial #60 $finish;
endmodule

// CHECK: top.b a5 b5 c15 d15 e15 f35
