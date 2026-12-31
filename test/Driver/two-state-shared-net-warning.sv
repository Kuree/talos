// RUN: talos --two-state %s -o %t 2>&1 | FileCheck %s --implicit-check-not=warning:
// RUN: %t | FileCheck %s --check-prefix=VALUE
// RUN: talos %s -o %t 2>&1 | FileCheck %s --check-prefix=NONE --allow-empty

// With two states, plain shared wires OR their drivers without masks or
// warnings. Where a released bit does not read 0 (pulled, wired-and, trireg,
// mixed-strength, or user-defined nettype), a driver that reads an untracked z
// drives 0 and warns once (IEEE 1800-2023 6.6.1, 6.6.5, 6.6.7, 14.16).

// NONE-NOT: warning:

module top;
  logic e;
  logic [3:0] d, v;
  always_comb v = e ? d : 'z;

  // Plain shared wire and single-driver wire: no warning.
  wire [3:0] shared, alone;
  assign shared = v;
  assign shared = e ? 'z : 4'b1111;
  assign alone = v;

  // Pulled net driven by variable that may hold z: one warning.
  tri1 [3:0] pulled;
  // CHECK: two-state-shared-net-warning.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.v' drives this pulled net to 0
  assign pulled = v;

  // The function of a net type resolves whole values (6.6.7).
  function automatic logic [3:0] any(input logic [3:0] drivers[]);
    any = 0;
    foreach (drivers[i]) any |= drivers[i];
  endfunction
  nettype logic [3:0] Any with any;
  Any resolved;
  // CHECK: :[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, the resolution function of this net gets 0 for z
  assign resolved = e ? d : 'z;

  // A clocking output gives z until it is driven (14.16). Plain wire gets no
  // warning; pulled net warns once.
  logic clk = 0;
  wire [3:0] plain_pins;
  tri1 [3:0] pulled_pins;
  assign plain_pins = d;
  clocking cb @(posedge clk);
    inout plain_pins;
    inout pulled_pins;
  endclocking
  initial #5 cb.plain_pins <= 4'b0101;
  // CHECK: :[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, this clocking output drives this pulled net to 0 where it gives z
  initial #5 cb.pulled_pins <= 4'b0101;

  initial begin
    d = 4'b0101; e = 1;
    #1 $display("%b %b %b", shared, alone, pulled);
    // VALUE: 0101 0101 0101
    e = 0;
    #1 $display("%b %b %b", shared, alone, pulled);
    // VALUE: 1111 0000 0000
  end
endmodule
