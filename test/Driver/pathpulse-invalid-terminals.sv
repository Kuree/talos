// RUN: not talos --std=1800-2023 --vpi=off -emit-slang %s -o /dev/null 2>&1 | FileCheck %s
// RUN: not talos --std=1800-2023 --vpi=full -DBAD_DIRECTION -emit-slang %s -o /dev/null 2>&1 | FileCheck %s

// CHECK: error: PATHPULSE$ requires valid module path input and output terminals

`timescale 1ns / 1ps
module top(input wire a, output wire y);
  assign y = a;
  specify
`ifdef BAD_DIRECTION
    specparam PATHPULSE$y$a = (1);
`else
    specparam PATHPULSE$a$missing = (1);
`endif
    (a => y) = 10;
  endspecify
endmodule
