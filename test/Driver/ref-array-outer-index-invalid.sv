// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// An element of a multidimensional fixed array passed by reference, or a
// member of a struct element, selected through an outer index that is out of
// range or has an X bit, is at an invalid index too: reading it gives the
// element's default value and writing it does nothing (IEEE 1800-2023 7.4.6).

module top;
  typedef byte b2 [0:3][0:1];
  typedef logic [3:0] l2 [-1:1][2:0];
  typedef struct { int x; logic [3:0] y; } st;
  typedef st sa [0:2];
  b2 a;
  l2 c;
  sa s;
  function automatic int rd(const ref b2 r, input int i, int j);
    return r[i][j];
  endfunction
  function automatic void wr(ref b2 r, input int i, int j, byte x);
    r[i][j] = x;
  endfunction
  function automatic logic [3:0] rl(const ref l2 r,
                                    input logic signed [1:0] i, int j);
    return r[i][j];
  endfunction
  function automatic void wl(ref l2 r, input int i, int j, logic [3:0] x);
    r[i][j] = x;
  endfunction
  function automatic int rx(const ref sa r, input int i);
    return r[i].x;
  endfunction
  function automatic void wy(ref sa r, input int i, logic [3:0] v);
    r[i].y = v;
  endfunction
  initial begin
    wr(a, 1, 0, 9);
    wr(a, 4, 0, 7);
    wr(a, -1, 1, 7);
    $display("a %0d %0d %0d %0d", rd(a, 1, 0), rd(a, 4, 0), rd(a, -1, 1),
             rd(a, 3, 1));
    wl(c, -1, 2, 4'h5);
    wl(c, 2, 0, 4'h6);
    $display("c %h %h %h %h", rl(c, 2'b11, 2), rl(c, 2'b10, 0),
             rl(c, 2'bx1, 2), c[1][0]);
    s[1].x = 4;
    wy(s, 1, 4'h3);
    wy(s, 5, 4'h7);
    $display("s %0d %0d %h %h", rx(s, 1), rx(s, 5), s[1].y, s[2].y);
  end
endmodule

// CHECK: a 9 0 0 0
// CHECK-NEXT: c 5 x x x
// CHECK-NEXT: s 4 0 3 x
