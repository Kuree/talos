// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 10.3.4, 16.4, 21.2.1.4. The value and strength change
// before either report runs. %t uses the later $timeformat (20.4.3).
`timescale 1ns/1ns
module child;
  bit en;
  wire n;
  assign (weak0, strong1) n = en;
endmodule

module top;
  child u();
  tri1 local_net;
  int i;
  wire [1:0] v;
  assign (pull0, pull1) v = 2'b10;
  initial begin
    #1 $timeformat(-9, 0, "A", 0);
    assert #0 (1) $display("%%v %V %v %v %0t", u.n, v[i++], local_net, $time);
    assert final (0) else $display("final %v", u.n);
    $display("index %0d", i);
    u.en = 1;
    $timeformat(-9, 0, "B", 0);
    #1 $display("now %v", u.n);
  end
endmodule

// CHECK: index 1
// CHECK-NEXT: %v We0 Pu0 Pu1 1B
// CHECK-NEXT: final We0
// CHECK-NEXT: now St1
