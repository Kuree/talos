// CLAUSE: matching nettypes
// XFAIL: *
// Slang rejects net M on a port of nettype N (UserDefPortTwoSided), though 6.22.6 b) says a renaming nettype matches.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK-DAG: {{^PASS$}}

package p;nettype logic N;nettype N M;endpackage
module dut_unit import p::*; (input N n,output wire y);assign y=n;endmodule
module top;import p::*;M n;wire y;assign n=1;dut_unit d(n,y);initial begin #1;if(y!==1)$fatal(1,"nettype alias");$display("PASS");$finish;end endmodule
