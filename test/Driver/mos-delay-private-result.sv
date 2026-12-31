// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Assigning the unobserved result on every path has the same effect as
// returning the value (13.4.1). The switch samples the delay at time 5 (28.16).
`timescale 1ns/1ns
module top;
  function int lag(int x);
    if (x > 0) lag = x;
    else lag = 1;
  endfunction
  function int saved(int x);
    if (x > 0) return x;
    return saved;
  endfunction
  bit d;
  int n = 2;
  wire src = d, a, b;
  nmos #(lag(n)) g(a,src,1'b1);
  nmos #(saved(n)) h(b,src,1'b1);
  initial begin
    #5 d = 1;
    #1 $display("%b%b",a,b);
    #2 $display("%b%b",a,b);
    // CHECK: 00
    // CHECK-NEXT: 11
  end
endmodule
