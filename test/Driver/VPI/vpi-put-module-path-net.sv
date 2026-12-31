// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-module-path-net.c -I%resource_dir/include -o %t.so
// RUN: talos --vpi=full -O1 %s %t.so -o %t.native
// RUN: %t.native | FileCheck %s --match-full-lines
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %s %t.so -o %t.bc
// RUN: %t.bc | FileCheck %s --match-full-lines

// A put with a delay removes the changes of a module path that wait, for a net
// as for a variable; one in pure transport mode or without a delay does not
// (IEEE 1800-2023 38.34). p, q, r, s are variables and w, x, y, z nets, each
// with the modes inertial, transport, pure transport and no delay.
// CHECK: 23 0000 0000 1
// CHECK-NEXT: 25 0000 0000 1
// CHECK-NEXT: 30 0011 0011 1

`timescale 1ns/1ns
module cell_(input wire a, output logic p = 0, q = 0, r = 0, s = 0, b = 0,
             output wire w, x, y, z);
  always @(a) begin
    p = a;
    q = a;
    r = a;
    s = a;
  end
  assign w = a, x = a, y = a, z = a;
  specify (a *> p, q, r, s, w, x, y, z, b) = 8; endspecify
endmodule

module top;
  bit a;
  wire p, q, r, s, b, w, x, y, z;
  cell_ u(a, p, q, r, s, b, w, x, y, z);
  task sample;
    $display("%0d %b%b%b%b %b%b%b%b %b", $time, p, q, r, s, w, x, y, z, b);
  endtask
  initial begin
    #20 a = 1;
    #3 sample();
    #2 sample();
    #5 sample();
  end
endmodule
