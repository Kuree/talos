// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

module top;
  function automatic real pick(input real d[]);
    return d[0];
  endfunction
  nettype real R with pick;
  nettype shortreal F;
  R r;
  F f;
  int hits;
  assign #2 r = 0.0;
  assign #2 f = 0.0;
  always @(r or f) hits++;
  initial begin
    // CHECK: 0000000000000000 00000000 0
    #1 $write("%h %h ", $realtobits(r), $shortrealtobits(f));
    #2 $display("%0d", hits);
  end
endmodule
