// RUN: talos %s -O0 --execution-tier=bytecode -o %t && %t | FileCheck %s

// IEEE 1800-2023 6.11.2, 10.4.2: a nonblocking assignment of a known value to
// a 4-state part of a class property clears the X bits the part held. The
// bytecode tier passed the value without its unknown bits, and the simulation
// ended with an error.

typedef struct {
  string s;
  integer n;
  logic b;
  time t;
} box_t;

class C;
  box_t r;
  integer a[2];
  logic g[2][2];
endclass

module top;
  C c = new;
  int i = 1;
  initial begin
    $display("%0d %b %b", c.r.n, c.r.b, c.g[1][0]);
    c.r.n <= 5;
    c.r.b <= 1;
    c.r.t <= 6;
    c.a[i] <= 7;
    c.g[i][0] <= 1;
    #1 $display("%0d %b %0d %0d %b", c.r.n, c.r.b, c.r.t, c.a[1], c.g[1][0]);
  end
endmodule

// CHECK: x x x
// CHECK-NEXT: 5 1 6 7 1
