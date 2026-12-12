// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/continuous-update.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  timeunit 1ns;
  timeprecision 1ns;
  bit src, pulse;
  logic startup, deposited, i, t, p, later;
  int wakes;
  assign #5 startup = 1'b0;
  assign #5 deposited = pulse;
  assign #5 i = src;
  assign #5 t = src;
  assign #5 p = src;
  assign #5 later = src;
  always @(deposited) wakes++;
  initial begin
    #1 $display("initial %b", startup);
    #6 src = 1; pulse = 1;
    #2 pulse = 0;
    #2 $display("before %b%b%b%b", i, t, p, later);
    #2 $display("after %b%b%b%b deposited=%b", i, t, p, later, deposited);
    #2 $display("end later=%b deposited=%b wakes=%0d", later, deposited, wakes);
  end
endmodule

// CHECK: startup 0 1
// CHECK-NEXT: initial 1
// CHECK-NEXT: startup 5 0
// CHECK-NEXT: before xxx0
// CHECK-NEXT: after xx11 deposited=1
// CHECK-NEXT: end later=x deposited=0 wakes=3
