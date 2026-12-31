// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Continuous assignments using $time or reading unwaited state through a
// callee must not re-evaluate when an unrelated signal changes.
module m_union;
  typedef union packed {
    bit [71:0] b;
    logic [71:0] raw;
  } U;
  U u;
  wire U n = u;
  wire [31:0] stamp = $time + 100 * n.b[65];
  logic [31:0] s0, s1, s2, s3, s4;

  initial begin
    #1 u.raw = 0;
    #1 u.raw[65] = 1'bx;
    #1 u.raw[65] = 1'bz;
    #1 s0 = stamp; u.raw[65] = 1'b1;
    #1 s1 = stamp; u.raw[65] = 1'bx;
    #1 u.raw[65] = 1'b0;
    #1 s2 = stamp; u.raw[65] = 1'b1;
    #1 s3 = stamp; u.raw[65] = 1'b0;
    #1 s4 = stamp;
    #10 $display("S:%0d %0d %0d %0d %0d", s0, s1, s2, s3, s4);
  end
endmodule

module m_time;
  bit a, b;
  wire [31:0] w1 = a;
  wire [31:0] w2 = $time + b;
  logic [31:0] t0, t1;

  initial begin
    a = 0; b = 0; #5;
    t0 = w2;
    a = 1; #1;
    t1 = w2;
    #15 $display("T:%0d %0d", t0, t1);
  end
endmodule

module m_unwaited;
  int g;
  bit a, b;
  wire w1, w2;
  function automatic logic f(bit x);
    return x ? g[0] : 1'b0;
  endfunction
  assign w1 = a;
  assign w2 = f(b);
  logic [1:0] u0, u1, u2;

  initial begin
    g = 0; a = 0; b = 1; #1;
    u0 = {w1, w2};
    g = 1; #1;
    u1 = {w1, w2};
    a = 1; #1;
    u2 = {w1, w2};
    #19 $display("U:%b %b %b", u0, u1, u2);
  end
endmodule

module m_c2b;
  typedef union packed {
    logic [3:0] raw;
    bit [3:0] b;
  } U4;
  U4 u;
  bit trig;
  wire [3:0] y;
  wire z;
  function automatic logic [3:0] peek(bit [3:0] x);
    return u.raw ^ {3'b0, x[0]};
  endfunction
  assign y = peek(u.b);
  assign z = trig;
  logic [3:0] c0, c1, c2;

  initial begin
    u.raw = 4'bxxxx; trig = 0; #1;
    c0 = y;
    u.raw = 4'b0000; #1;
    c1 = y;
    trig = 1; #1;
    c2 = y;
    #20 $display("C:%b %b %b", c0, c1, c2);
  end
endmodule

module top;
  m_union u_union();
  m_time u_time();
  m_unwaited u_unwaited();
  m_c2b u_c2b();
endmodule

// CHECK: S:0 104 5 107 8
// CHECK: T:0 0
// CHECK: U:00 00 10
// CHECK: C:xxxx xxxx xxxx
