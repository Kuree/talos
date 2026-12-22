// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A nonblocking write to a variable part-select of a 2-state union member
// affects only the bits in range (IEEE 1800-2023 11.5.1), not the next element
// or variable.
module top;
  union { logic [31:0] w; byte b [4]; } u [2];
  bit clock;
  int i = 6;
  initial begin
    foreach (u[k]) u[k].w = '1;
    u[0].b[1][i+:4] <= 0;
    u[0].b[3][i+:4] <= #1 0;
    u[1].b[2][i+:4] <= @(posedge clock) 0;
    i = -2;
    u[1].b[1][i+:4] <= 0;
    #2 clock = 1;
    // CHECK: 3fff3fff ff3ffcff
    #1 $display("%h %h", u[0].w, u[1].w);
  end
endmodule
