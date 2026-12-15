// RUN: talos -O0 -Wno-multiple-always-assigns %s -o %t
// RUN: %t | FileCheck %s

// Each always_comb writes one element of a shared queue, dynamic array or
// associative array and reads it back, so it watches the container (two blocks
// writing one variable need -Wno-multiple-always-assigns, IEEE 1800-2023
// 9.2.2.2). Storing
// the value an element already holds is no change (IEEE 1800-2023 9.4.2) and
// wakes neither block: they settle instead of waking each other forever.

module native_container_same_value_store;
  int q[$];
  int d[];
  int a[int];
  int q0, q1, d0, d1, a0, a1;

  always_comb begin q[0] = 5; q0 = q[0]; end
  always_comb begin q[1] = 6; q1 = q[1]; end
  always_comb begin d[0] = 7; d0 = d[0]; end
  always_comb begin d[1] = 8; d1 = d[1]; end
  always_comb begin a[0] = 1; a0 = a[0]; end
  always_comb begin a[1] = 2; a1 = a[1]; end

  initial begin
    q = '{0, 0};
    d = new[2];
    #1 $display("q=%0d,%0d d=%0d,%0d a=%0d,%0d", q0, q1, d0, d1, a0, a1);
    // CHECK: q=5,6 d=7,8 a=1,2
    $finish;
  end
endmodule
