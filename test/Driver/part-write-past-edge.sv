// RUN: talos -O0 %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=FOUR

// A part-select that goes over an edge writes only the bits that exist. The
// others of a union member with 2-state bits keep their X and Z, whether the
// union is packed or not and whatever refers to it (IEEE 1800-2023 6.11.2, 7.3,
// 11.5.1, 13.5.2, 25.5.4).
// FOUR: packed zz10
// TWO: packed 0010
// FOUR-NEXT: field xzxz1z10xzxzxzxz
// TWO-NEXT: field 0000101000000000
// FOUR-NEXT: struct xzxzxz01xzxzxzxz
// TWO-NEXT: struct 0000000100000000
// FOUR-NEXT: next zzzzzz11
// TWO-NEXT: next 00000011
// FOUR-NEXT: add zzzzzz01
// TWO-NEXT: add 00000001
// FOUR-NEXT: default 01zzzzzz
// TWO-NEXT: default 01000000
// FOUR-NEXT: passed 01zzzz11
// TWO-NEXT: passed 01000011
// FOUR-NEXT: port zzzzzz01
// TWO-NEXT: port 00000001
// FOUR-NEXT: port 11zzzz01
// TWO-NEXT: port 11000001
typedef union packed { logic [3:0] raw; bit [3:0] bits; } small_t;
typedef struct packed { bit [1:0][3:0] a; bit [7:0] b; } pair_t;
typedef union packed { logic [15:0] raw; pair_t f; } packed_t;
typedef union { logic [15:0] raw; pair_t f; } holder_t;
typedef union { logic [7:0] raw; bit [7:0] bits; } byte_t;
interface bus;
  byte_t u;
  modport m(ref .p(u.bits));
endinterface
module top;
  bus i();
  virtual bus.m v;
  small_t s;
  holder_t h;
  byte_t x;
  int k = -1;
  task automatic run();
    packed_t t;
    t.raw = {8{2'bxz}};
    t.f.a[0][k+:3] = 3'b101;
    t.f.a[0][k+4+:3] = 3;
    $display("field %b", t.raw);
  endtask
  function automatic void low(ref bit [7:0] d);
    d[k+:3] = '1;
  endfunction
  function automatic void high(ref bit [7:0] d = x.bits);
    d[k+7+:4] = 4'b1101;
  endfunction
  function automatic void both(ref bit [7:0] d);
    low(d);
  endfunction
  initial begin
    s.raw = 'z;
    s.bits[k+:3] = 3'b101;
    $display("packed %b", s.raw);
    run();
    h.raw = {8{2'bxz}};
    h.f.a[0][k+:3] = 3'b011;
    $display("struct %b", h.raw);
    x.raw = 'z;
    x.bits[k+:3] <= '1;
    #1 $display("next %b", x.raw);
    x.raw = 'z;
    x.bits[k+:3] += 3'd2;
    $display("add %b", x.raw);
    x.raw = 'z;
    high();
    $display("default %b", x.raw);
    both(x.bits);
    $display("passed %b", x.raw);
    v = i;
    i.u.raw = 'z;
    v.p[1:0] = 2'b01;
    $display("port %b", i.u.raw);
    v.p[k+7+:3] = '1;
    $display("port %b", i.u.raw);
  end
endmodule
