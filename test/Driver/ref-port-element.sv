// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A ref port may be an element of an array or a member of a structure or
// union, each of which is a variable of its own: the port reads, writes and
// waits for that part alone (IEEE 1800-2023 23.3.3.2).
typedef struct { logic [6:0] a; bit [3:0] b; real d; } T;
module leaf(ref logic [6:0] a, ref bit [3:0] b, ref real d);
  always @(a, b, d) $strobe("%0t a=%b b=%0d d=%0.1f", $time, a, b, d);
  initial #4 b = 9;
endmodule
module mid(ref T t, ref logic [31:0] w);
  leaf l(t.a, t.b, t.d);
  initial #5 w = 32'hx;
endmodule
module top;
  T t[3][2];
  union { int i; logic [31:0] w; } u;
  mid m(t[1][0], u.w);
  always @(u.w) $display("%0t w=%h", $time, u.w);
  initial begin
    // CHECK: 1 a=000010x b=0 d=0.0
    #1 t[1][0].a = 7'b10x;
    // CHECK-NEXT: 3 a=000010x b=0 d=1.5
    #1 t[0][0].a = 9; t[1][1].b = 1;
    #1 t[1][0].d = 1.5;
    // CHECK-NEXT: 4 a=000010x b=9 d=1.5
    // CHECK-NEXT: 5 w=xxxxxxxx
    // CHECK-NEXT: 9 1
    #3 $display("%0d %0d", t[1][0].b, t[1][1].b);
  end
endmodule
