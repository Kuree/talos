// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s --check-prefix=CHECK --check-prefix=TWO
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR

// Each address is evaluated once, including an address that names no element.
module top;
  function automatic int mark(int n, string tag);
    $write("%s", tag);
    return n;
  endfunction
  function automatic logic [1:0] unknown(string tag);
    $write("%s", tag);
    return 'x;
  endfunction

  int a[4] = '{10, 20, 30, 40}, pair[2], n;
  logic [3:0] bits = 15;
  logic v;
  initial begin
    pair = a[mark(1, "BAD"):mark(2, "BAD")];
    a[mark(1, "BAD"):mark(2, "BAD")] = pair;
    pair = a[mark(1, "R") +: 2];
    $display("%0d %0d", pair[0], pair[1]);
    a[mark(0, "W") +: 2] = pair;
    $display("%0d %0d", a[0], a[1]);
    n = a[mark(9, "R")];
    $display("%0d", n);
    a[mark(9, "W")] = 8;
    $display("%0d", a[0]);
    v = bits[unknown("R")];
    $display("%b", v);
    bits[unknown("W")] = 0;
    $display("%h", bits);
    // CHECK: {{^}}R20 30
    // CHECK-NEXT: {{^}}W20 30
    // CHECK-NEXT: {{^}}R0
    // CHECK-NEXT: {{^}}W20
    // FOUR-NEXT: {{^}}Rx
    // FOUR-NEXT: {{^}}Wf
    // TWO-NEXT: {{^}}R1
    // TWO-NEXT: {{^}}We
  end
endmodule
