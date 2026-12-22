// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A streaming target with a range writes only the selected elements (IEEE
// 1800-2023 11.4.14.4): in a union the others keep their X and Z bits, and each
// nonblocking update keeps the elements that the others write.
module top;
  typedef union { logic [31:0] w; byte b [4]; } union_t;
  class C;
    union_t u;
  endclass
  union_t u, v;
  union { int i; byte b [4]; } two;
  int first = 1;
  C c = new;
  initial begin
    u.w = 'z;
    {>>{u.b with [0:1]}} = 16'h1234;
    v.w = 'z;
    {>>{v.b with [first+:2]}} <= 16'h1234;
    c.u.w = 'z;
    {>>{c.u.b with [2:3]}} = 16'h1234;
    two.i = '1;
    {>>{two.b with [0:1]}} <= 16'h1234;
    // CHECK: zzzz3412 zz3412zz 3412zzzz ffff3412
    #1 $display("%h %h %h %h", u.w, v.w, c.u.w, two.i);
  end
endmodule
