// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/continuous-stream.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  timeunit 1ns;
  timeprecision 1ns;
  logic [3:0] q[0:1];
  wire [3:0] w[0:1];
  assign #5 {>>{q with [1]}} = 4'ha;
  assign #5 {>>{w with [1]}} = 4'hb;
  initial repeat (2) begin
    #3 $display("%h%h %h%h", q[0], q[1], w[0], w[1]);
  end
endmodule
// CHECK: 3x 3z
// CHECK-NEXT: 3a 3b
