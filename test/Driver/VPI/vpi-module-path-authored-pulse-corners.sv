// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=read --timing=min -O0 -emit-sim %s -o %t.min.mlir
// RUN: env TALOS_TEST_INPUT=%t.min.mlir TALOS_TEST_CORNER=min %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.AuthoredPathPulseCorners
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ -O3 -emit-sim %s -o %t.typ.mlir
// RUN: env TALOS_TEST_INPUT=%t.typ.mlir TALOS_TEST_CORNER=typ %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.AuthoredPathPulseCorners
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=max -O3 -emit-sim %s -o %t.max.mlir
// RUN: env TALOS_TEST_INPUT=%t.max.mlir TALOS_TEST_CORNER=max %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.AuthoredPathPulseCorners
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ --execution-tier=native -O3 %s -o %t.native && %t.native
// RUN: cd %S && talos --std=1800-2023 --top=top --vpi=full --timing=typ --execution-tier=bytecode -O3 %s -o %t.bytecode && %t.bytecode

`timescale 1ns / 1ps
module authored_pulse_leaf(input wire a, b, c, d, \a.b , g, j,
                           input wire [1:0] u, v,
                           output wire y$bit, r, w, n, e, p, o,
                           output wire [1:0] z);
  assign y$bit = a;
  assign r = b;
  assign w = c;
  assign n = d;
  assign e = \a.b ;
  assign p = g;
  assign o = j;
  assign z = u & v;
  function automatic int pulse_error();
    return 6;
  endfunction
  function automatic int pulse_reject();
    return 2;
  endfunction

  specify
    specparam PATHPULSE$ = (1:2:3, 4:5:6);
    specparam PATHPULSE$a$y$bit = (1:1.5:2, 3.4:4.6:5.8);
    specparam PATHPULSE$b$r = (1:2:3);
    specparam \PATHPULSE$a.b$e = (4:5:6);
    specparam PATHPULSE$d$n = (1:2:3, pulse_error());
    specparam [7:0] PATHPULSE$g$p = (1.4:2.6:3.2, 3.5:5.3:6.7);
    specparam PATHPULSE$j$o = (pulse_reject(), 6:7:8);
    specparam PATHPULSE$u$z = (5, 6), PATHPULSE$v$z = (8, 9);
  endspecify
  specify
    (a => y$bit) = 10;
    (b => r) = (15:16:17);
    (c => w) = 12;
    (d => n) = 10;
    (\a.b => e) = 13;
    (g => p) = 14;
    (j => o) = 12;
    (u, v *> z) = 20;
  endspecify
endmodule

module top;
  logic a = 0;
  wire observed;
  authored_pulse_leaf plain(a, 1'b0, 1'b0, 1'b0, 1'b0, 1'b0, 1'b0, 2'b0, 2'b0,
                            observed, , , , , , , );
  authored_pulse_leaf annotated(a, 1'b0, 1'b0, 1'b0, 1'b0, 1'b0, 1'b0, 2'b0, 2'b0,
                                , , , , , , , );
  initial begin
    $sdf_annotate("Inputs/vpi-module-path-authored-pulse-corners.sdf", annotated);
    #20 a = 1;
    #1.75 a = 0;
    #8.5;
    // The path-specific typ limits are 1.5ns/4.6ns. The module-wide
    // reject limit is 2ns and would cancel this 1.75ns pulse.
    if (observed !== 1'bx) $fatal(1, "expected X from authored PATHPULSE$");
    #2;
    if (observed !== 1'b0) $fatal(1, "expected the trailing edge");
    $finish;
  end
endmodule
