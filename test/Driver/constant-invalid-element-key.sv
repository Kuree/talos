// RUN: talos --two-state %s -o %t && %t | FileCheck %s

// An unknown in a member of an unpacked key invalidates the key (7.8.5).
module top;
  typedef struct { logic [3:0] a; } S;
  typedef logic [64:0] A[2];
  localparam S bad = '{4'b0x01};
  localparam A high = '{65'bz, 1};
  int h[S], g[A];
  initial begin
    h['{1}] = 5;
    g['{0,1}] = 6;
    $display("%0d %0d", h[bad], g[high]);
    h[bad] = 7;
    g[high] = 8;
    $display("%0d %0d", h['{1}], g['{0,1}]);
  end
endmodule
// CHECK: 0 0
// CHECK-NEXT: 5 6
