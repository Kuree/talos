// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a change of another argument evaluates the selector of
// a strength too, and the monitor goes on watching the queue that the selector
// reads. So it does after a time step without a change, and after one in which
// the strength changed alone (21.2.1.4).
module top;
  int q[$] = '{0};
  bit other, enable;
  wire [1:0] w;
  assign (weak1, weak0) w = 2'b10;
  assign (strong1, strong0) w[1] = enable ? 1'b1 : 1'bz;
  function automatic int pick(int v);
    $display("pick %0d", v);
    return v;
  endfunction
  initial begin
    $monitor("%0d %b %v", $time, other, w[pick(q[0])]);
    #1 other = 1;
    #1;
    #1 q[0] = 1;
    #1 enable = 1;
    #1;
    #1 q[0] = 0;
    #1 $finish(0);
  end
endmodule

// CHECK: pick 0
// CHECK-NEXT: 0 0 We0
// CHECK-NEXT: pick 0
// CHECK-NEXT: 1 1 We0
// CHECK-NEXT: pick 1
// CHECK-NEXT: 3 1 We1
// CHECK-NEXT: pick 1
// CHECK-NEXT: 4 1 St1
// CHECK-NEXT: pick 0
// CHECK-NEXT: 6 1 We0
// CHECK-NOT: pick
