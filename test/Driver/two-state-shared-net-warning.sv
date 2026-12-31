// RUN: talos --two-state %s -o %t 2>&1 | FileCheck %s --implicit-check-not=warning:
// RUN: %t | FileCheck %s --check-prefix=VALUE
// RUN: talos %s -o %t 2>&1 | FileCheck %s --check-prefix=NONE --allow-empty

// With two states a variable cannot hold z. A driver that reads such a z drives
// 0, and says so if its net has other drivers (IEEE 1800-2023 6.6.1).

// NONE-NOT: warning:

module top;
  logic e;
  logic [3:0] d, v;
  always_comb v = e ? d : 'z;

  wire [3:0] shared, alone;
  // CHECK: two-state-shared-net-warning.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.v' drives this shared net to 0
  assign shared = v;
  assign shared = e ? 'z : 4'b1111;
  assign alone = v;

  // The function of a net type resolves whole values (6.6.7).
  function automatic logic [3:0] any(input logic [3:0] drivers[]);
    any = 0;
    foreach (drivers[i]) any |= drivers[i];
  endfunction
  nettype logic [3:0] Any with any;
  Any resolved;
  // CHECK: :[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, the resolution function of this net gets 0 for z
  assign resolved = e ? d : 'z;

  // A clocking output gives z until it is driven (14.16).
  logic clk = 0;
  wire [3:0] pins;
  assign pins = d;
  clocking cb @(posedge clk);
    inout pins;
  endclocking
  // CHECK: :[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, this clocking output drives its shared net to 0 where it gives z and before its first drive
  initial #5 cb.pins <= 4'b0101;

  initial begin
    d = 4'b0101; e = 1;
    #1 $display("%b %b", shared, alone);
    // VALUE: 0101 0101
    e = 0;
    #1 $display("%b %b", shared, alone);
    // VALUE: 0000 0000
  end
endmodule
