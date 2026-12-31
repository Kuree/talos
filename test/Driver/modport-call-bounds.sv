// RUN: talos -O0 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Either bound of a select can call a constant function. The select reads,
// awaits and drives only the bits between both (9.2.2.2.1, 11.5.1, 11.5.3).
interface Vars;
  logic [3:0] a = 9, b = 6;
  modport m(input .p({a, b}), output .o({a, b}));
endinterface
interface Nets;
  wire [3:0] a, b;
  modport m(output .o({a, b}));
endinterface
module Use(Vars.m x, Nets.m n, input bit [7:0] d);
  function automatic int f(input int k); return k; endfunction
  always_comb if ($time) $display("wait %0t %b", $time, x.p[5:f(2)]);
  assign n.o[5:f(2)] = d[5:2];
  assign n.o[7:6] = d[7:6];
  assign n.o[1:0] = d[1:0];
  initial #5 begin
    x.o[f(3):2]++;
    $display("%h", x.p);
    x.o[f(9):f(6)] = 4'h0;
    $display("%h", x.p);
  end
endmodule
module top;
  Vars i();
  Nets n();
  bit [7:0] d = 8'h96;
  Use u(i, n, d);
  initial begin
    #1 $display("%h", {n.a, n.b});
    i.a = 1;
    d = ~d;
    #1 $display("%h", {n.a, n.b});
    i.b = 2;
    #1 i.a = 7;
  end
endmodule

// CHECK: 96
// CHECK-NEXT: 69
// CHECK-NEXT: wait 2 0100
// CHECK-NEXT: wait 3 1100
// CHECK-NEXT: 76
// CHECK-NEXT: 36
// CHECK-NEXT: wait 5 1101
