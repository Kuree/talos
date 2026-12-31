// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Each dimension must be in range. An invalid inner subscript must not
// reach the next row, even when that row exists (7.4.5).
module top;
  typedef struct { int k; real r; } S;
  class C;
    S rows[2][2];
  endclass
  C c = new;
  int i, j, hits;
  initial begin #1; forever @(c.rows[1][0].r) hits++; end
  initial begin
    #2 c.rows[1][0].r = $bitstoreal(64'h7ff8000000000012);
    #1 c.rows[i][j].k = 0;
    #1 j = 2; c.rows[i][j].r = 1.0;
    #1 $display("%0d %h", hits, $realtobits(c.rows[1][0].r));
    i = 1; j = 0; c.rows[i][j].r = -0.0;
    #1 $display("%0d %h", hits, $realtobits(c.rows[1][0].r));
  end
endmodule
// CHECK: 1 7ff8000000000012
// CHECK-NEXT: 2 8000000000000000
