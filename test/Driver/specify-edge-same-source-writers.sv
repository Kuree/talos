// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 30.4.1, 30.4.3, 30.5.3: a redundant write of the same value
// by a second process reacting to the same edge preserves the pending path
// transition, while an unrelated process woken in a later epoch overrides it.
// CHECK: direct=11 fn=11 nba=11 slow=11 override=5

`timescale 1ns/1ns

module m_direct(input wire a, d, output logic y = 0);
  always @(posedge a) y = d;
  always @(posedge a) #0 y = d;
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module m_fn(input wire a, d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge a) put(d);
  always @(posedge a) #0 put(d);
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module m_nba(input wire a, d, output logic y = 0);
  function automatic void put(input logic v); y <= v; endfunction
  always @(posedge a) put(d);
  always @(posedge a) #0 put(d);
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module m_slow(input wire a, d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge a) put(d);
  always @(posedge a) #2 put(d);
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module m_override(input wire a, r, d, output logic y = 0);
  always @(posedge a) y <= d;
  always @(posedge r) y = d;
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module top;
  bit a = 0, r = 0, d = 1;
  wire yd, yf, yn, ys, yo;
  int td = -1, tf = -1, tn = -1, ts = -1, to = -1;

  m_direct ud(a, d, yd);
  m_fn uf(a, d, yf);
  m_nba un(a, d, yn);
  m_slow us(a, d, ys);
  m_override uo(a, r, d, yo);

  always @(posedge yd) td = $time;
  always @(posedge yf) tf = $time;
  always @(posedge yn) tn = $time;
  always @(posedge ys) ts = $time;
  always @(posedge yo) to = $time;

  initial begin
    #5 a = 1;
    #0 r = 1;
    #20 $display("direct=%0d fn=%0d nba=%0d slow=%0d override=%0d",
                 td, tf, tn, ts, to);
    $finish(0);
  end
endmodule
