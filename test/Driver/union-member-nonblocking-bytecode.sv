// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A nonblocking write to a member of a union updates only that member's bits
// when it commits: a write to another member in between stays (IEEE 1800-2023
// 10.4.2). always_comb does not wait for the bits it writes (9.2.2.2.1).
module top;
  typedef union { byte b; logic [31:0] w; struct { byte p, q; } s; } union_t;
  union_t u, array[2];
  union { int a; longint b; } written;
  int high, runs;
  always_comb begin
    written.a <= 1;
    high = int'(written.b >> 32);
    runs++;
  end
  initial begin
    u.w = '1;
    array[1].w = '1;
    u.b <= 1;
    array[1].s.q <= 2;
    u.w = 0;
    array[1].w = 0;
    // CHECK: 00000001 00000200
    #1 $display("%h %h", u.w, array[1].w);
    u.w = 0;
    u.b[6:4] <= 5;
    u.w = 32'hzz000000;
    // CHECK-NEXT: zz000050
    #1 $display("%h", u.w);
    // CHECK-NEXT: 1
    $display("%0d", runs);
  end
endmodule
