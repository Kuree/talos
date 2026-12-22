// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A write to a part of a union in a class property changes only its own bits,
// also when a nested union or padding lies around them (IEEE 1800-2023 7.3).
module top;
  typedef union { logic [15:0] w; bit [7:0] b [2]; } inner_t;
  typedef union {
    logic [63:0] w;
    struct { inner_t inner; logic q; } nested;
    struct { logic [7:0] a; logic [15:0] c; } padded;
  } outer_t;
  class C;
    outer_t u;
  endclass
  C c = new;
  initial begin
    c.u.w = 'z;
    c.u.nested.inner.b[1] = 0;
    // CHECK: zzzzzzzzzzzz00zz
    $display("%h", c.u.w);
    c.u.w = 'z;
    c.u.padded.a[3:0] = 0;
    // CHECK-NEXT: zzzzzzzzzzzzzzz0
    $display("%h", c.u.w);
  end
endmodule
