// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.3: a static unpacked union starts as the default of its
// first member. Only an event of that member is a new synchronization object
// (6.17); an event of a later member is no part of the default and must not
// be written over the first member.

typedef union { int i; event e; } int_first_t;
typedef struct { bit [3:0] a; logic [3:0] b; int c = 9; } member_t;
typedef union { member_t s; event e; } struct_first_t;
typedef union { event e; int i; } event_first_t;
typedef struct { int_first_t u; int k; } holder_t;

class Owner;
  static int_first_t shared;
endclass

module top;
  int_first_t plain;
  holder_t holder;
  struct_first_t record;
  event_first_t x, y;
  int hits;

  initial begin
    $display("int first %0d %0d %0d", plain.i, holder.u.i, Owner::shared.i);
    $display("struct first %b %b %0d", record.s.a, record.s.b, record.s.c);
    $display("event first %0d %0d", x.e == null, x.e == y.e);
    fork begin @(y.e) hits++; end join_none
    #1 -> x.e;
    #1 -> y.e;
    #1 $display("hits %0d", hits);
  end
endmodule

// CHECK: int first 0 0 0
// CHECK-NEXT: struct first 0000 xxxx 9
// CHECK-NEXT: event first 0 0
// CHECK-NEXT: hits 1
