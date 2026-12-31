// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Passing a property by ref adds the array and index to the parent wait.
class C;
  int q[$] = {0, 0};
endclass
module top;
  C h[2];
  int i;
  function automatic void inc(ref int x);
    x++;
  endfunction
  initial #0 forever @* fork inc(h[i].q[0]); join
  initial begin
    h[0] = new;
    h[1] = new;
    #1 h[0].q[1] = 1;
    #1 h[1].q[1] = 2;
    #1 i = 1;
    #1 $display("counts %0d %0d", h[0].q[0], h[1].q[0]);
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: counts 0 1
