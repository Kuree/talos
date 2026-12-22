// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A nonblocking assignment may write a packed select of a packed select of a
// member of an unpacked union, with indices of the time of the statement
// (IEEE 1800-2023 7.3, 7.4.6, 10.4.2, 11.5.1).
module top;
  typedef union {
    logic [3:0][7:0] p;
    logic [31:0] i;
  } u_t;
  typedef struct {
    byte low;
    u_t u;
    byte high;
  } s_t;
  u_t u;
  s_t s;
  u_t list[2];
  integer unknown = 'x;
  int j, k;
  class C;
    u_t u;
  endclass
  C c = new;
  initial begin
    u.i = 0;
    s.low = 0;
    s.high = 0;
    s.u.i = 0;
    list[0].i = 0;
    list[1].i = 0;
    c.u.i = 0;
    u.p[2][3] <= 1;
    #1;
    // CHECK: 00080000
    $display("%h", u.i);
    k = 1;
    u.p[k][7:4] <= 4'ha;
    k = 3;
    j = 1;
    u.p[k][j+:3] <= 5;
    k = 0;
    #1;
    // CHECK-NEXT: 0a08a000
    $display("%h", u.i);
    // An unknown or invalid index writes nothing.
    u.p[unknown][1] <= 1;
    u.p[1][unknown] <= 1;
    k = 4;
    u.p[k][1] <= 1;
    // Only the bits that exist are written, and none of the element beside.
    k = 0;
    j = 6;
    u.p[k][j+:4] <= '1;
    k = 2;
    j = -2;
    u.p[k][j+:4] <= '1;
    #1;
    // CHECK-NEXT: 0a0ba0c0
    $display("%h", u.i);
    k = 3;
    j = 6;
    s.u.p[k][j+:4] <= '1;
    k = 0;
    j = -2;
    s.u.p[k][j+:4] <= '1;
    #1;
    // CHECK-NEXT: 00 c0000003 00
    $display("%h %h %h", s.low, s.u.i, s.high);
    k = 1;
    list[k].p[k][9-:2] <= 3;
    list[k].p[k][3:0] <= 4'b1010;
    c.u.p[k][3] <= 1;
    #1;
    // CHECK-NEXT: 00000a00 00000000 00000800
    $display("%h %h %h", list[1].i, list[0].i, c.u.i);
  end
endmodule
