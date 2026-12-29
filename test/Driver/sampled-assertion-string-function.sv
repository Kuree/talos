// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1: a function call in a sampled assertion expression or
// $sampled() is called at evaluation time on the sampled string argument, so
// module variables read inside the function body take their current values.
module top;
  int n;
  string s = "A";
  bit c;
  function automatic int f(input string t);
    return (t == "A" ? 0 : 10) + n;
  endfunction
  initial repeat (3) begin
    #1 n++;
    c <= !c;
    $display("proc %0d", $sampled(f(s)));
    s = n[0] ? "B" : "A";
  end
  assert property (@(c) f(s) == (n[0] ? 10 : 0) + n + 1)
    $display("prop P");
  else
    $display("prop F");
endmodule

// CHECK: proc 1
// CHECK-NEXT: prop P
// CHECK-NEXT: proc 12
// CHECK-NEXT: prop P
// CHECK-NEXT: proc 3
// CHECK-NEXT: prop P
