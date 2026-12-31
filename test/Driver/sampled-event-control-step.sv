// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// An event control on sampled values occurs in the time step after the one in
// which its sources change, also for several changes in one step, for changes
// back and for a part of a variable (IEEE 1800-2023 9.4.2, 16.5.1).
module top;
  bit [3:0] a;
  logic [2:0] x = 0;
  struct packed { bit [3:0] h, l; } p;
  function automatic bit [3:0] sum();
    return $sampled(a) + $sampled(p.l);
  endfunction
  int n;
  always @($sampled(a)) begin
    n++;
    $display("a%0d %0t", n, $time);
    a = a;
  end
  initial begin
    @(sum()) $display("sum %0t", $time);
  end
  initial @($sampled(x)) $display("x %0t", $time);
  always @($sampled(p.l)) $display("p %0t", $time);
  initial begin
    #4 a = 1;
    #1;
    #3 a = 2;
    a = 1;
    a = 3;
    #1;
    #2 a <= 4;
    #1;
    #3 p.l = 5;
    #0 x[1] = 1'bx;
    #1 p.l = 6;
    #1;
    #1 p.h = 3;
    #1 $finish(0);
  end
endmodule

// CHECK-DAG: a1 5
// CHECK-DAG: sum 5
// CHECK: a2 9
// CHECK-NEXT: a3 12
// CHECK-DAG: x 16
// CHECK-DAG: p 16
// CHECK: p 17
