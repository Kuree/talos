// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --pulse-reject-percent=25 --pulse-error-percent=50 -O3 -emit-sim %s -o %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.ModulePathSDFPulseOrder
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --pulse-reject-percent=25 --pulse-error-percent=50 -O3 --execution-tier=native %s -o %t.native
// RUN: %t.native
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --pulse-reject-percent=25 --pulse-error-percent=50 -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode

module pulse_leaf(input a, b, c, d, e, f, g, h, output q, r, s, t, u, v, x, w);
  timeunit 1ns / 1ns;
  assign q = a;
  assign r = b;
  assign s = c;
  assign t = d;
  assign u = e;
  assign v = f;
  assign x = g;
  assign w = h;
  specify
    specparam PATHPULSE$a$q = (7, 8);
    (a => q) = 10;
    (b => r) = 10;
    (c => s) = 10;
    (d => t) = 10;
    (e => u) = 2000000;
    (f => v) = 14;
    (g => x) = 2;
    (h => w) = 2;
  endspecify
endmodule

module top;
  timeunit 1ns / 1ps;
  logic b = 0;
  wire q, r, s, t, u, v, x, w;
  pulse_leaf dut(1'b0, b, 1'b0, 1'b0, 1'b0, 1'b0, 1'b0, 1'b0,
                 q, r, s, t, u, v, x, w);
  initial begin
    $sdf_annotate("Inputs/vpi-module-path-pulse-order.sdf", dut);
    $sdf_annotate("Inputs/vpi-module-path-pulse-increments.sdf", dut);
    #25 b = 1;
    #4 b = 0;
    #17;
    // The 25%/50% limits were applied to 10ns and rounded to 3ns/5ns.
    // The later IOPATH changes the delay to 20ns and preserves those limits.
    if (r !== 1'bx) $fatal(1, "expected X from the retained SDF pulse limits");
    #4;
    if (r !== 1'b0) $fatal(1, "expected the delayed trailing edge");
    $finish;
  end
endmodule
