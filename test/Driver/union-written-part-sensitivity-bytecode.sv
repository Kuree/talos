// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// always_latch waits for every part of a union that it reads and does not
// write, compared by longest static prefix, also by another member's name (IEEE
// 1800-2023 9.2.2.2.1, 11.5.3), and not for the part it writes.
module top;
  typedef logic [15:0] half_t;
  typedef struct { byte p, q; half_t r; } parts_t;
  typedef union { half_t h [1:2]; logic [31:0] w; parts_t s; } union_t;
  union_t a, b, c, d, e [2];
  int runs [5];
  always_latch begin a.w[15:0] = a.h[2]; runs[0]++; end
  always_latch begin b.w[15:0] <= b.w[31:16]; runs[1]++; end
  always_latch begin c.h[1] = c.s.r; runs[2]++; end
  always_latch begin d.s.p <= d.w[23:16]; runs[3]++; end
  always_latch begin e[1].s.q = e[1].w[23:16]; runs[4]++; end
  initial
    for (int k = 1; k < 4; k++) begin
      a.w[31:16] = k;
      b.w[31:16] = k;
      c.w[31:16] = k;
      d.w[31:16] = k;
      e[1].w[31:16] = k;
      e[1].w[7:0] = k;
      // CHECK: 00010001 00010001 00010001 0001xx01 00010101 '{1, 1, 1, 1, 1}
      // CHECK-NEXT: 00020002 00020002 00020002 0002xx02 00020202 '{2, 2, 2, 2, 2}
      // CHECK-NEXT: 00030003 00030003 00030003 0003xx03 00030303 '{3, 3, 3, 3, 3}
      #1 $display("%h %h %h %h %h %0p", a.w, b.w, c.w, d.w, e[1].w, runs);
    end
endmodule
