// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A continuous assignment, a gate, a port and a concatenation can drive a
// member of a net that is an unpacked union (IEEE 1800-2023 6.7.1, 7.3). The
// bits outside the member stay at z.
module child(output wire logic [3:0] o, input wire logic [3:0] i);
  assign o = ~i;
endmodule

module top;
  typedef struct {logic [1:0] x; logic y;} pair_t;
  typedef union {logic [7:0] a; logic [3:0] b; logic c[2]; pair_t s;} word_t;
  typedef struct {logic k; word_t u;} outer_t;
  typedef union {logic [199:0] a; logic [69:0] b;} wide_t;
  logic e = 1;
  logic [7:0] v = 8'h5a;
  logic [3:0] h = 4'h3;
  logic [199:0] wide = {50{4'h9}};
  wire word_t whole, shared, parts, gates, delayed, port, joined;
  tri1 word_t pull;
  wand word_t both;
  wire outer_t nested;
  wire word_t array[1:0];
  wire wide_t big;

  assign whole.a = v;
  assign shared.b = e ? h : 'z;
  assign shared.a = e ? 'z : v;
  assign parts.s.y = e;
  assign pull.a = e ? 8'bz0zz01zz : 8'h00;
  assign both.a = v;
  assign both.b = h;
  assign nested.u.b = h;
  assign nested.k = e;
  assign array[0].a = v;
  assign array[1].b[2] = e;
  assign big.b = wide[69:0];
  assign #3 delayed.a = v;
  bufif1 g[3:0](gates.b, h, e);
  child child(port.b, h);
  assign {joined.a[7], joined.b} = {e, h};

  bit woken = 0;
  initial #1 @(shared.a) woken = 1;

  initial begin
    repeat (2) begin
      #4 $display("%b %b %b %b", whole.a, shared.a, parts.s.y, pull.a);
      $display("%b %b %b %b %b", both.a, nested.u.a, nested.k, array[0].a,
               array[1].a);
      $display("%h %b %b %b %b", big.b, delayed.a, gates.a, port.a, joined.a);
      e = 0;
      v = ~v;
      h = 4'h8;
      wide = ~wide;
    end
    $display("%b %b", woken, big.a[199:70] === 130'bz);
  end
endmodule

// CHECK:      01011010 zzzz0011 1 10110111
// CHECK-NEXT: 01010010 zzzz0011 1 01011010 zzzzz1zz
// CHECK-NEXT: 199999999999999999 01011010 zzzz0011 zzzz1100 1zzz0011
// CHECK-NEXT: 10100101 10100101 0 00000000
// CHECK-NEXT: 10100000 zzzz1000 0 10100101 zzzzz0zz
// CHECK-NEXT: 266666666666666666 10100101 zzzzzzzz zzzz0111 0zzz1000
// CHECK-NEXT: 1 1
