// RUN: talos -O3 --two-state %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 %s -o %t.4s && %t.4s | FileCheck %s --check-prefix=FOUR

// A conducting MOS switch passes a directly expressible released source on
// (IEEE 1800-2023 28.7, 28.10), and warns once for an opaque 4-state variable
// source on a pulled net under --two-state.

module top;
  bit en = 0, d = 0;
  wire a, b, c;
  tri1 t, tp, tc;
  logic u;
  assign u = en ? 1'b0 : 1'bz;
  assign (strong0, highz1) a = en ? 1'b0 : 1'bz;
  assign (weak0, weak1) a = 1'b1;
  bufif1 (strong0, highz1) g(b, d, en);
  assign (weak0, weak1) b = 1'b1;
  // WARN: :[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.u' drives this pulled net to 0
  nmos n(c, u, 1'b1);
  pullup(c);
  nmos h(t, en ? 1'b0 : 1'bz, 1'b1);
  pmos hp(tp, en ? 1'b0 : 1'bz, 1'b0);
  cmos hc(tc, en ? 1'b0 : 1'bz, 1'b1, 1'b0);
  initial begin
    repeat (4) begin
      #1 $display("%b%b%b%b%b%b", a, b, c, t, tp, tc);
      {d, en} = {d, en} + 1'b1;
    end
  end
endmodule
// TWO: 110111
// TWO-NEXT: 000000
// TWO-NEXT: 110111
// TWO-NEXT: 010000
// FOUR: 111111
// FOUR-NEXT: 000000
// FOUR-NEXT: 111111
// FOUR-NEXT: 010000
