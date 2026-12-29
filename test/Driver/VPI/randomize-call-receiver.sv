// RUN: talos -O3 --vpi=full %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode --vpi=full %s -o %t
// RUN: %t | FileCheck %s

// Each call computing a receiver owns one argument list (37.42).
module top;
  class C;
    rand int x;
    constraint valid { x == 17; }
  endclass
  C c = new;
  int n, i = 3;
  function automatic C pick(int a);
    n += a;
    return c;
  endfunction
  initial begin
    void'(pick(1).randomize());
    void'(pick(i).randomize());
    #1 $display("calls=%0d x=%0d", n, c.x);
    // CHECK: calls=4 x=17
  end
endmodule
