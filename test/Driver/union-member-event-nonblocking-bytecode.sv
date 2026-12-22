// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A nonblocking assignment with an event control to a 2-state element of a
// union writes known bits over X and Z ones (IEEE 1800-2023 7.3, 9.4.5).
module top;
  union { logic [31:0] w; byte b [4]; } u;
  bit clock;
  initial begin
    u.w = 'z;
    u.b[1] <= @(posedge clock) 6;
    #1 clock = 1;
    // CHECK: zzzz06zz
    #1 $display("%h", u.w);
  end
endmodule
