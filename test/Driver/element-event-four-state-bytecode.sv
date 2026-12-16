// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2: an event control on an element of a queue or dynamic
// array waits for a change of that element; a write to another element of
// the same array is no change of it, at any width of a 4-state element. An
// element of a null queue reads as x (7.4.5, Table 7-1).

module top;
  logic q1[$];
  logic [7:0] q8[$];
  logic [15:0] q16[$];
  logic [64:0] q65[$];
  logic [7:0] d8[];
  logic [7:0] empty[$];
  initial begin
    q1 = '{0, 0};
    q8 = '{0, 0};
    q16 = '{0, 0};
    q65 = '{0, 0};
    d8 = new[2];
    fork
      forever @(q1[0]) $display("%0t q1[0]=%b", $time, q1[0]);
      forever @(q8[0]) $display("%0t q8[0]=%b", $time, q8[0]);
      forever @(q16[0]) $display("%0t q16[0]=%h", $time, q16[0]);
      forever @(q65[0]) $display("%0t q65[0]=%h", $time, q65[0]);
      forever @(d8[0]) $display("%0t d8[0]=%b", $time, d8[0]);
    join_none
    #1 q1[1] = 1; q8[1] = 5; q16[1] = 5; q65[1] = 5; d8[1] = 5;
    #1 q1[1] = 'x; q8[1] = 'x; q16[1] = 'x; q65[1] = 'x; d8[1] = 'x;
    #1 q1[0] = 1; q8[0] = 1; q16[0] = 1; q65[0] = 1; d8[0] = 1;
    #1 $display("%0t empty[0]=%b", $time, empty[0]);
    $finish;
  end
endmodule

// CHECK-NOT: {{^[12] }}
// CHECK-DAG: 3 q1[0]=1
// CHECK-DAG: 3 q8[0]=00000001
// CHECK-DAG: 3 q16[0]=0001
// CHECK-DAG: 3 q65[0]=00000000000000001
// CHECK-DAG: 3 d8[0]=00000001
// CHECK: 4 empty[0]=xxxxxxxx
