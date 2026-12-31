// RUN: rm -rf %t && mkdir -p %t
// RUN: cd %t && talos -O0 %s -o %t/o0 && ./o0 && FileCheck %s --input-file=%t/out.vcd
// RUN: cd %t && talos -O3 %s -o %t/o3 && ./o3 && FileCheck %s --input-file=%t/out.vcd
// RUN: cd %t && talos -O3 --vpi=full %s -o %t/full && ./full && FileCheck %s --input-file=%t/out.vcd
// RUN: cd %t && talos -O3 --execution-tier=bytecode %s -o %t/bc && ./bc && FileCheck %s --input-file=%t/out.vcd

// Package function variables live under the synthetic root and keep their
// package and function names in VCD declarations so distinct variables never
// collide (IEEE 1800-2023 21.7.2.3).
// CHECK-DAG: $var integer 32 [[PFV:[^ ]+]] p::f.v [31:0] $end
// CHECK-DAG: $var integer 32 [[PFF:[^ ]+]] p::f.f [31:0] $end
// CHECK-DAG: $var integer 32 [[PGV:[^ ]+]] p::g.v [31:0] $end
// CHECK-DAG: $var integer 32 [[QFF:[^ ]+]] q::f.f [31:0] $end
// CHECK: #1
// CHECK-DAG: b1101 [[PFV]]
// CHECK-DAG: b1111 [[PFF]]
// CHECK: #2
// CHECK-DAG: b11011 [[PGV]]
// CHECK-DAG: b11100 [[QFF]]

`timescale 1ns/1ns
package p;
  function int f(input int x);
    int v;
    v = x;
    return 15;
  endfunction
  function int g(input int x);
    int v;
    v = x;
    g = 10;
  endfunction
endpackage

package q;
  function int f(input int x);
    return x * 4;
  endfunction
endpackage

module top;
  int a, b, c;
  initial begin
    $dumpfile("out.vcd");
    $dumpvars;
    #1 a = p::f(13);
    #1 b = p::g(27);
       c = q::f(7);
    #1 $display("%0d %0d %0d %0d %0d", a, b, c, p::f.f, q::f.f);
  end
endmodule
