// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --vpi=full --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A ref port may be an unpacked array or a packed array of packed elements under
// --vpi=full (IEEE 1800-2023 23.3.3.2, 37.14).
typedef struct packed { logic [2:0] a; bit b; } pair;
module child(ref logic [3:0] m[0:3], ref int q[2][3], ref logic s,
             ref logic [1:0][3:0] p, ref pair [2:0] t);
  initial begin
    m[1] = 5;
    q[1][2] = 7;
    s = 1;
    p[1] = 9;
    t[2].a = 3;
  end
endmodule
module top;
  logic [3:0] arr[0:3];
  int q[2][3];
  logic s;
  logic [1:0][3:0] p = 0;
  pair [2:0] t = 0;
  child u(arr, q, s, p, t);
  initial begin
    #1;
    // CHECK: 5 7 1 90 600
    $display("%0d %0d %0d %h %h", arr[1], q[1][2], s, p, t);
  end
endmodule
