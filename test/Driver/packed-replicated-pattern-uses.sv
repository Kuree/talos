// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A replicated packed value wider than 128 bits reaches every kind of
// destination as data (IEEE 1800-2023 10.4.2, 10.9.1).

module top;
  typedef logic [15:0][127:0] t;
  typedef struct { int k; t v; } s_t;
  typedef bit [7:0][63:0] u;
  t a, b, c, e; s_t s; t q[$]; t m[int]; u d, f; int n;
  mailbox #(t) mb = new;
  t arr[2];
  wire t w;
  logic clk = 0;
  logic [127:0] p = 128'h1234_5678_9abc_def0_0fed_cba9_8765_4321;
  logic g = 0;
  assign w = g ? '{default: 128'd5} : '{default: p};
  function automatic t id(t x); return x; endfunction
  function automatic void out(output t x, input logic [127:0] y);
    x = '{default: y};
  endfunction
  class C;
    t v;
    function new(logic [127:0] y); v = '{default: y}; endfunction
  endclass
  C o;
  always_ff @(posedge clk) begin
    a <= '{default: p};
    b <= #2 '{default: 128'd7};
    arr[n] <= '{default: p};
    s.v <= '{default: 128'd3};
    d <= '{default: 64'd9};
    if (o != null) o.v <= '{default: 128'd11};
  end
  function automatic void show(string k, t x);
    $display("%s %h %h x=%0d", k, x[0], x[15], $countbits(x, 'x, 'z));
  endfunction
  initial begin
    show("w", w); g = 1; #1 show("w", w);
    o = new(p); show("o", o.v); n = 1;
    #1 clk = 1;
    #1 show("a", a); show("arr", arr[1]); show("s", s.v); show("o", o.v);
    $display("d %h", d);
    #3 show("b", b);
    q.push_back('{default: p});
    q.push_front('{default: 128'd1});
    q[1] = '{default: 128'd2};
    show("q0", q[0]); show("q1", q[1]);
    m[3] = '{default: p}; show("m", m[3]);
    mb.put('{default: 128'd4}); mb.get(c); show("mb", c);
    show("id", id('{default: p})); out(e, 128'd6); show("out", e);
    $display("%b %b", e == t'('{default: 128'd6}), e === t'('{default: p}));
    c = g ? '{default: 128'd8} : '{default: p}; show("sel", c);
    force a = '{default: 128'd12}; show("force", a); release a; show("rel", a);
    f = '{default: 64'hff}; $display("f %h", f ^ d);
    fork begin automatic t l = '{default: p}; #1 show("fork", l); end join
  end
endmodule

// CHECK: w 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
// CHECK-NEXT: w 00000000000000000000000000000005 00000000000000000000000000000005 x=0
// CHECK-NEXT: o 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
// CHECK-NEXT: a 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
// CHECK-NEXT: arr 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
// CHECK-NEXT: s 00000000000000000000000000000003 00000000000000000000000000000003 x=0
// CHECK-NEXT: o 0000000000000000000000000000000b 0000000000000000000000000000000b x=0
// CHECK-NEXT: d 00000000000000090000000000000009000000000000000900000000000000090000000000000009000000000000000900000000000000090000000000000009
// CHECK-NEXT: b 00000000000000000000000000000007 00000000000000000000000000000007 x=0
// CHECK-NEXT: q0 00000000000000000000000000000001 00000000000000000000000000000001 x=0
// CHECK-NEXT: q1 00000000000000000000000000000002 00000000000000000000000000000002 x=0
// CHECK-NEXT: m 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
// CHECK-NEXT: mb 00000000000000000000000000000004 00000000000000000000000000000004 x=0
// CHECK-NEXT: id 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
// CHECK-NEXT: out 00000000000000000000000000000006 00000000000000000000000000000006 x=0
// CHECK-NEXT: 1 0
// CHECK-NEXT: sel 00000000000000000000000000000008 00000000000000000000000000000008 x=0
// CHECK-NEXT: force 0000000000000000000000000000000c 0000000000000000000000000000000c x=0
// CHECK-NEXT: rel 0000000000000000000000000000000c 0000000000000000000000000000000c x=0
// CHECK-NEXT: f 00000000000000f600000000000000f600000000000000f600000000000000f600000000000000f600000000000000f600000000000000f600000000000000f6
// CHECK-NEXT: fork 123456789abcdef00fedcba987654321 123456789abcdef00fedcba987654321 x=0
