// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A write to a part of a nested 2-state union leaves the X and Z bits around it,
// and one out of range writes nothing (IEEE 1800-2023 7.3, 11.5.1).
module top;
  typedef union { bit m; bit [7:0] q; } inner_t;
  union {
    logic [15:0] w;
    struct { inner_t a; } s;
    inner_t array [2];
  } u;
  int i = 1;
  initial begin
    u.w = 'x;
    u.s.a.m = 0;
    // CHECK: xxxxxxxxxxxxxxx0
    $display("%b", u.w);
    u.w = 'x;
    u.array[1].q[i+:2] = 0;
    // CHECK-NEXT: xxxxx00xxxxxxxxx
    $display("%b", u.w);
    u.w = 'x;
    i = 9;
    u.array[0].q[i+:2] = 0;
    // CHECK-NEXT: xxxxxxxxxxxxxxxx
    $display("%b", u.w);
  end
endmodule
