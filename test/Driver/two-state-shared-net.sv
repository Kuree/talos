// RUN: talos -O0 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// With two states, a bit that a driver gives as z still takes no part in the
// resolution of a net with other drivers, a pull or a charge (IEEE 1800-2023
// 6.6.1 to 6.6.5, 28.12.1). What is left as z reads as 0, so the
// result is the one with four states with 0 for z.

typedef struct packed { logic [3:0] hi, lo; } Pair;

module OutVar(input logic en, input logic [7:0] d, output logic [7:0] o);
  assign o = en ? d : 'z;
endmodule

module InOut(input logic en, input logic [7:0] d, inout wire [7:0] b);
  assign b = en ? d : 8'hzz;
endmodule

module top;
  parameter logic [7:0] Off = 8'hzz;
  logic e1, e2;
  logic [7:0] d1, d2;
  logic [1:0] s;

  function automatic logic [7:0] early(logic e, logic [7:0] x);
    if (e) return x;
    return 'z;
  endfunction
  function automatic logic [7:0] half(logic e, logic [7:0] x);
    logic [7:0] t;
    t = 'z;
    if (e) t[3:0] = x[3:0];
    else t[7:4] = x[7:4];
    half = t;
  endfunction
  function logic [7:0] choose(logic [1:0] k, logic [7:0] x);
    casez (k)
      2'b1?: choose = x;
      2'b01: choose = {4'bz, x[3:0]};
      default: choose = 'z;
    endcase
  endfunction

  wire [7:0] plain, func, part, cased, slices, outs, bidi, named, patt;
  wire [7:0] decl = e1 ? d1 : 'z;
  wire logic [7:0] between = e1 ? d1 : 'z;
  tri1 [7:0] up;
  tri0 [7:0] down;
  wand [7:0] all;
  wor [7:0] any;
  trireg [7:0] kept;
  wire [7:0] weakly;

  assign plain = e1 ? d1 : Off;
  assign plain = e2 ? d2 : 'z;
  assign func = early(e1, d1);
  assign func = early(e2, d2);
  assign part = half(e1, d1);
  assign part = half(!e1, d2);
  assign cased = choose(s, d1);
  assign cased = s == 0 ? d2 : s == 1 ? {d2[7:4], 4'bz} : 'z;
  assign {slices[0 +: 4], slices[4 +: 4]} = e1 ? {d1[3:0], d1[7:4]} : 'z;
  assign slices[7:2] = e2 ? d2[7:2] : 'z;
  assign slices[1:0] = e2 ? d2[1:0] : 'z;
  OutVar o1(e1, d1, outs);
  OutVar o2(e2, d2, outs);
  InOut b1(e1, d1, bidi);
  InOut b2(e2, d2, bidi);
  assign decl = e2 ? d2 : 'z;
  assign named = between;
  assign named = e2 ? d2 : 'z;
  assign patt = Pair'{hi: d1[7:4], lo: 4'bz};
  assign patt = {4'bz, d2[3:0]};
  assign up = e1 ? d1 : 'z;
  assign down = e1 ? d1 : 'z;
  assign down = e2 ? d2 : 'z;
  assign all = e1 ? d1 : 'z;
  assign all = e2 ? d2 : 'z;
  assign any = e1 ? d1 : 'z;
  assign any = e2 ? d2 : 'z;
  assign kept = e1 ? d1 : 'z;
  assign (weak0, weak1) weakly = 8'h0f;
  assign weakly = e1 ? d1 : 'z;

  task show(string name);
    #1 $display("%s: %b %b %b %b %b", name, plain, func, part, cased, slices);
    $display("  %b %b %b %b %b", outs, bidi, decl, named, patt);
    $display("  %b %b %b %b %b %b", up, down, all, any, kept, weakly);
  endtask

  initial begin
    d1 = 8'h5a; d2 = 8'hc3; s = 0; e1 = 1; e2 = 0;
    show("first");
    // CHECK: first: 01011010 01011010 11001010 11000011 01011010
    // CHECK-NEXT: 01011010 01011010 01011010 01011010 01010011
    // CHECK-NEXT: 01011010 01011010 01011010 01011010 01011010 01011010
    e1 = 0; e2 = 1; s = 1;
    show("second");
    // CHECK: second: 11000011 11000011 01010011 11001010 11000011
    // CHECK-NEXT: 11000011 11000011 11000011 11000011 01010011
    // CHECK-NEXT: 11111111 11000011 11000011 11000011 01011010 00001111
    e2 = 0; s = 2;
    show("nobody");
    // CHECK: nobody: 00000000 00000000 01010011 01011010 00000000
    // CHECK-NEXT: 00000000 00000000 00000000 00000000 01010011
    // CHECK-NEXT: 11111111 00000000 00000000 00000000 01011010 00001111
    force plain = 8'h99;
    e1 = 1;
    #1 $display("forced %b", plain);
    // CHECK: forced 10011001
    release plain;
    #1 $display("released %b", plain);
    // CHECK: released 01011010
    $finish;
  end
endmodule
