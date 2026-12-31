// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-module-path-parts.c -I%resource_dir/include -o %t.so
// RUN: talos --vpi=full -O1 %s %t.so -o %t.native
// RUN: %t.native | FileCheck %s --match-full-lines
// RUN: talos --vpi=full -O1 --execution-tier=bytecode %s %t.so -o %t.bc
// RUN: %t.bc | FileCheck %s --match-full-lines

// A put covers the value of a net until a driver changes the net (IEEE
// 1800-2023 38.34). On a net with module paths each bit is on its own: a change
// that a path delivers uncovers the bits that it changes and no others. This is
// so for a put on a bit and for one on the whole net, for descending and
// ascending ranges and beyond 64 and 128 bits.
//
// At 22 a put gives 1 to bit 0 of each net and at 32 x to all of each net. The
// paths bring 1 to bit 1 at 28 and to the last bit at 38. The driver of bit 1
// falls at 40, which shows at 48 and not before.
// CHECK: 21 0000 0000 0 0 0 0 0 0
// CHECK-NEXT: 23 0001 1000 1 0 0 1 0 0
// CHECK-NEXT: 29 0011 1100 1 1 0 1 1 0
// CHECK-NEXT: 33 xxxx xxxx x x x x x x
// CHECK-NEXT: 39 1xxx xxx1 x x 1 x x 1
// CHECK-NEXT: 41 1xxx xxx1 x x 1 x x 1
// CHECK-NEXT: 47 1xxx xxx1 x x 1 x x 1
// CHECK-NEXT: 49 1x0x x0x1 x 0 1 x 0 1

`timescale 1ns/1ns
module cell_ #(int W = 4) (input wire a, b, output wire [W-1:0] w,
                           output wire [0:W-1] v);
  assign w = {b, {W-3{1'b0}}, a, 1'b0};
  assign v[0] = 1'b0, v[1] = a, v[W-1] = b, v[2:W-2] = '0;
  specify (a, b *> w, v) = 8; endspecify
endmodule

module top;
  bit a, b;
  wire [3:0] w4;
  wire [0:3] v4;
  wire [69:0] w70;
  wire [0:69] v70;
  wire [129:0] w130;
  wire [0:129] v130;
  cell_ u4 (a, b, w4, v4);
  cell_ #(70) u70 (a, b, w70, v70);
  cell_ #(130) u130 (a, b, w130, v130);
  task show;
    $display("%0d %b %b %b %b %b %b %b %b", $time, w4, v4, w70[0], v70[1],
             w70[69], v130[0], w130[1], v130[129]);
  endtask
  initial begin
    #20 a = 1;
    #1 show;
    #2 show;
    #6 show;
    #1 b = 1;
    #3 show;
    #6 show;
    #1 a = 0;
    #1 show;
    #6 show;
    #2 show;
  end
endmodule
