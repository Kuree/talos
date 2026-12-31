// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The same storage can be described by a single real and by the first
// field in a repeated group (7.3). Read only the arm that was written.
module top;
  typedef struct { real x, y; } Pair;
  typedef Pair Rows[2];
  typedef union { Rows left; Rows right; } Same;
  typedef union { real first; Rows rows; } Overlap;
  Same a, b;
  Overlap c, d;
  int wakes;
  always @(b.left[1].y) wakes++;
  initial begin
    a.left[1].y = 3.0;
    c.first = 7.0;
    #1 b <= #2 a;
    d <= #1 c;
    #3 $display("%0d %0d %0d", wakes, $rtoi(b.left[1].y), $rtoi(d.first));
    // CHECK: 1 3 7
  end
endmodule
