// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

class Box;
  int x;
  function int get(); return x; endfunction
endclass
module top;
  int n = 3;
  bit clk;
  function automatic void put(ref int x, input int v); x = v; endfunction
  function automatic int f();
    Box b = new;
    put(b.x, n);
    return b.get();
  endfunction
  function automatic int g(int i);
    Box b = new;
    b.x = n + i;
    return b.x;
  endfunction
  always @(posedge clk) begin
    $display("%0d", $past(f()));
    for (int i = 1; i <= 1; i++) $display("%0d", $past(g(i)));
  end
  initial repeat (3) begin
    #1 n += 2; clk = 1;
    #1 clk = 0;
  end
endmodule

// CHECK: 3
// CHECK-NEXT: 4
// CHECK-NEXT: 3
// CHECK-NEXT: 4
// CHECK-NEXT: 5
// CHECK-NEXT: 6
