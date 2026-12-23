// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A constraint may ask for the size of a type and the dimensions of an array:
// they are constants, or state if the array has a dynamic size, and the size of
// a random dynamic array or queue is random (IEEE 1800-2023 18.3, 18.4, 20.6.2,
// 20.7).
module top;
  typedef struct { int a; int b; } pair;
  class C #(int W = 8);
    int fixed[4], dynamic[];
    bit [W-1:0] word;
    byte map[int];
    rand bit [7:0] a, b, c, d, e, f;
    rand bit signed [7:0] g;
    rand bit [3:0] q[$];
    rand int m[2][5:1];
    rand int h;
    function int total(int scale);
      total = 0;
      for (int i = 0; i < $size(m); i++) total += $bits(m[i]) * scale;
      total += $size(dynamic);
    endfunction
    constraint k {
      h == total(2);
      a == $bits(pair) / 8;
      b == $size(fixed) + $size(map);
      c == $bits(word) + $left(m, 2);
      d == $size(dynamic);
      e == $clog2($size(dynamic) + 5);
      f == $high(dynamic) + $low(dynamic) + $dimensions(m);
      g == $increment(m) + $increment(m, 2) + $increment(dynamic);
      $size(q) == $size(fixed) - 1;
      foreach (m[i, j]) m[i][j] == $size(m, 2) * i + $right(m, 2) * j;
    }
  endclass
  C #(16) c = new;
  int v, w, list[];
  initial begin
    c.dynamic = new[7];
    c.map[3] = 1;
    c.map[5] = 1;
    if (!c.randomize()) $display("failed");
    $display("%0d %0d %0d %0d %0d %0d %0d", c.a, c.b, c.c, c.d, c.e, c.f, c.g);
    $display("%0d %0d %p", c.h, c.q.size(), c.m);
    c.dynamic = new[2];
    if (!c.randomize() with { a >= $bits(a); $size(dynamic) == 2; })
      $display("failed");
    $display("%0d %0d %0d", c.d, c.e, c.f);
    list = new[6];
    if (!std::randomize(v, w) with {
          v == $bits(w); w == $size(list) + $size(c.m);
        })
      $display("failed");
    $display("%0d %0d", v, w);
  end
endmodule

// CHECK: 8 6 21 7 4 9 -1
// CHECK-NEXT: 647 3 '{'{5, 4, 3, 2, 1}, '{10, 9, 8, 7, 6}}
// CHECK-NEXT: 2 3 4
// CHECK-NEXT: 32 8
