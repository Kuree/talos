// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A whole struct assignment publishes its real member even when the
// same NaN is stored again. The integral views compare bits (6.12, 9.4.2).
module top;
  typedef struct { real r; longint i; } S;
  S a, b;
  bit enabled = 1;
  int numbers, bits, tags, guarded;
  always @(a.r iff enabled) guarded++;
  always @(a.r) numbers++;
  always @($realtobits(a.r)) bits++;
  always @(a.i) tags++;
  initial begin
    #1 b.r = -0.0; a = b;
    #1 $display("zero %0d %0d %0d", numbers, bits, tags);
    b.r = $bitstoreal(64'h7ff8000000000005);
    a = b;
    #1 a = b;
    #1 $display("nan %0d %0d %0d", numbers, bits, tags);
    a.i = 2;
    #1 $display("sibling %0d %0d", numbers, guarded);
    b.i = 1;
    a = b;
    #1 $display("both %0d %0d %0d %0d", numbers, bits, tags, guarded);
  end
endmodule

// CHECK: zero 0 1 0
// CHECK-NEXT: nan 2 2 0
// CHECK-NEXT: sibling 2 2
// CHECK-NEXT: both 3 2 2 3
