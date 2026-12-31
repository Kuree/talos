// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A switch passes on a change of the strength of its source also where the
// value of the source stays, and the strength can decide the value behind the
// switch (IEEE 1800-2023 28.12.1). A net delay of the source delays the
// strength change too before the switch passes it on (28.16).
`timescale 1ns/1ns
module top;
  logic v = 1, more = 0, on = 1;
  wire #5 source;
  wire out, direct;
  assign (weak0, weak1) source = v;
  assign (strong0, strong1) source = more ? v : 1'bz;
  nmos #1 (out, source, on);
  nmos (direct, source, on);
  assign (pull0, pull1) out = 0;
  assign (pull0, pull1) direct = 0;

  wire #5 other;
  wire behind;
  assign (weak0, weak1) other = v;
  assign (strong0, strong1) other = more ? v : 1'bz;
  nmos #1 (behind, other, on);
  assign (pull0, pull1) behind = 0;

  initial begin
    #10 $display("%b %b %b", out, direct, behind);
    more = 1;
    #8 $display("%b %b %b", out, direct, behind);
    more = 0;
    #8 $display("%b %b %b", out, direct, behind);
    $display("%v %v", source, other);
  end
endmodule

// CHECK:      0 0 0
// CHECK-NEXT: 1 1 1
// CHECK-NEXT: 0 0 0
// CHECK-NEXT: We1 We1
