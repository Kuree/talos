// REQUIRES: native-elf
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-port-select-write.c -I%resource_dir/include -o %t.so
// RUN: timeout 600 talos --vpi=full %s %t.so -o %t.sim
// RUN: timeout 300 %t.sim | FileCheck %s

// CHECK: variable part-select: 00101100
// CHECK-NEXT: net bit-select: 10000000
// CHECK-NEXT: net part-select: 10111100
// CHECK-NEXT: indexed part-select: 00010100
// CHECK-NEXT: variable bit-select: 10010100
// CHECK-NEXT: holds: r=10010100 w=10111100
// CHECK-NEXT: driver changed: w=10001000
// CHECK-NEXT: alias driver changed: w=01001000

`timescale 1ns/1ns

module nibble(input var logic [3:0] v);
endmodule

module single_bit(input var logic v);
endmodule

module upper(input wire [1:0] high);
  single_bit net_bit(high[1]);
endmodule

module tb;
  timeunit 1ns;
  timeprecision 1ns;

  logic [7:0] r = 0;
  logic [3:0] drive = 0;
  logic [1:0] high_drive = 0;
  wire [7:0] w;
  assign w[5:2] = drive;
  assign w[7:6] = high_drive;
  assign w[1:0] = 2'b00;
  int index = 2;
  nibble var_part(r[5:2]);
  nibble net_part(w[5:2]);
  nibble indexed_part(r[index+:4]);
  single_bit var_bit(r[7]);
  upper upper_view(w[7:6]);

  initial begin
    #4 $display("holds: r=%b w=%b", r, w);
    #1 drive = 4'b0010;
    #1 $display("driver changed: w=%b", w);
    #1 high_drive = 2'b01;
    #1 $display("alias driver changed: w=%b", w);
    $finish;
  end
endmodule
