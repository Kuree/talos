// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The members of an untagged union share its storage, and a 2-state member of a
// packed struct with a 4-state one is part of a 4-state value (IEEE 1800-2023
// 7.2.1, 7.3). A write to a part of a 2-state member changes only that part:
// the X and Z bits around it stay.
module top;
  typedef struct packed { bit [3:0] a; logic [3:0] b; } mixed_t;
  typedef union packed { bit [7:0] a; logic [7:0] b; } packed_t;
  typedef union {
    logic [31:0] word;
    struct { byte a; byte b[2]; byte c; } bytes;
    struct { logic [7:0] a; byte b; logic [15:0] c; } both;
  } union_t;
  class C;
    union_t u, array[2];
    mixed_t m;
    packed_t p;
  endclass
  C c = new;
  union_t queue[$], assoc[string];
  int i = 1;
  initial begin
    // CHECK: member xzxzxz05
    c.u.word = 32'hxzxz_xzxz; c.u.bytes.a = 5; $display("member %h", c.u.word);
    // CHECK-NEXT: beside xzxzxz05
    c.u.word = 32'hxzxz_xzxz; c.u.both.a = 5; $display("beside %h", c.u.word);
    // CHECK-NEXT: element xz05xzxz
    c.array[1].word = 32'hxzxz_xzxz; c.array[i].bytes.b[i] = 5;
    $display("element %h", c.array[1].word);
    // CHECK-NEXT: slice xz0201xz
    c.u.word = 32'hxzxz_xzxz; c.u.bytes.b[0:1] = '{1, 2};
    $display("slice %h", c.u.word);
    // CHECK-NEXT: bits xzx5xzxz
    c.u.word = 32'hxzxz_xzxz; c.u.bytes.b[i][3:0] = 5;
    $display("bits %h", c.u.word);
    // CHECK-NEXT: nonblocking xzx5xzxz
    c.u.word = 32'hxzxz_xzxz; c.u.bytes.b[i][3:0] <= 5;
    #1 $display("nonblocking %h", c.u.word);
    // CHECK-NEXT: queue xzxzxz05, assoc xzxzxz05
    queue.push_back(c.u); queue[0].word = 32'hxzxz_xzxz; queue[0].bytes.a = 5;
    assoc["k"].word = 32'hxzxz_xzxz; assoc["k"].bytes.a = 5;
    $display("queue %h, assoc %h", queue[0].word, assoc["k"].word);
    // CHECK-NEXT: struct xz11xz10
    c.m = 8'bxz10_xz10; c.m.a[0] = 1; $display("struct %b", c.m);
    // CHECK-NEXT: packed union xz100101
    c.p.b = 8'bxz10_xz10; c.p.a[3:0] = 5; $display("packed union %b", c.p.b);
  end
endmodule
