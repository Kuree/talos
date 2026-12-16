// RUN: talos -O1 --two-state %s -o %t && %t 2>/dev/null | FileCheck %s

// IEEE 1800-2023 11.4.6, 11.4.13, 12.5.1, 19.5.4: two-state execution keeps
// the x and z bits of a constant wildcard pattern formed by a conditional, a
// cast or a select of a parameter or specparam, as it keeps a literal's, so
// ==?, inside, casez and wildcard bins treat them as do-not-care bits as in a
// four-state run.

module top;
  localparam logic [3:0] P = 4'b1?00;
  bit [3:0] v = 4'b1100;
  specify
    specparam S = 4'b?100;
  endspecify
  function automatic int item(bit [3:0] x);
    casez (x)
      (1 ? 4'b0?11 : 4'b0): return 1;
      P[3:0]: return 2;
      default: return 0;
    endcase
  endfunction
  covergroup values;
    a: coverpoint v { wildcard bins q[] = {(1 ? 4'b1?00 : 4'b0)}; }
    b: coverpoint v { wildcard bins q[] = {$unsigned(4'b1?00)}; }
    c: coverpoint v { wildcard bins q[] = {P}; }
  endgroup
  values g;
  initial begin
    $display("eq=%0d inside=%0d case=%0d,%0d spec=%0d",
             v ==? (1 ? 4'b1?00 : 4'b0), v inside {(1 ? 4'b1?0? : 4'b0)},
             item(4'b0111), item(v), v ==? (1 ? S : 4'b0));
    g = new;
    g.sample();
    $display("a=%0.2f b=%0.2f c=%0.2f", g.a.get_inst_coverage(),
             g.b.get_inst_coverage(), g.c.get_inst_coverage());
  end
endmodule

// CHECK: eq=1 inside=1 case=1,2 spec=1
// CHECK-NEXT: a=50.00 b=50.00 c=50.00
