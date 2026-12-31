// RUN: talos %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Each input transition evaluates four single delays and one pair (28.16).
module top;
  bit d;
  int t[2] = '{3, 2};
  function automatic int ix(int n);
    $write("I");
    return n;
  endfunction
  wire #(t[ix(1)]) a;
  assign a = d;
  wire #(t[ix(1)]) b = d;
  wire c, e, f, src = d;
  assign #(t[ix(1)]) c = d;
  buf #(t[ix(1)]) g(e, d);
  nmos #(t[ix(1)], t[ix(0)]) h(f, src, 1'b1);
  initial begin
    #5 $display("start");
    d = 1;
    #4 $display("%b", {a,b,c,e,f});
    d = 0;
    #4 $display("%b", {a,b,c,e,f});
  end
endmodule
// CHECK: start
// CHECK-NEXT: IIIIII11111
// CHECK-NEXT: IIIIII00000
