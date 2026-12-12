// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/continuous-siblings.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  timeunit 1ns;
  timeprecision 1ns;
  bit a, b;
  assign #4 {a, b} = 2'b11;
  initial #6 $display("sum %0d", a + b);
endmodule
// CHECK: 4 first 1 peer 1
// CHECK-NEXT: 4 peer 1
// CHECK-NEXT: 4 peer 0
// CHECK-NEXT: sum 1
