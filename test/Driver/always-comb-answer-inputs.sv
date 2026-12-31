// RUN: talos -O3 --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: talos -O3 -DHOLD --explain-scheduler %s -o %t.hold 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t.hold | FileCheck %s
// RUN: talos -O3 -DBLOCKING --explain-scheduler %s -o %t.blocking 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t.blocking | FileCheck %s
// RUN: talos -O3 -DRELAY --native-scheduler=generic --mlir-timing %s -o %t.relay 2>&1 | FileCheck %s --check-prefix=RELAY
// RUN: %t.relay | FileCheck %s

// The last request rises with tag 2. Its answer can wake the requester
// again, but cannot change the tag or its copies (4.4.2, 4.7, 9.4.2.3).
// PLAN-NOT: no fast clock loop
// RELAY: talos exchange filter:
// CHECK: 4 0011
module top;
  bit clk, go, kill, a, b, answer, z;
  int tag, n = 4;
  always #2 clk = !clk;
  always_ff @(posedge clk) go <= !go;
`ifdef RELAY
  bit captured;
  always_ff @(negedge clk) tag <= tag + 1;
  always @(posedge a) captured = tag[1];
  always_comb answer = captured;
`elsif BLOCKING
  always @(negedge clk) tag = tag + 1;
  always @(posedge a iff go) answer = tag[1];
`else
  always_ff @(negedge clk) tag <= tag + 1;
`ifdef HOLD
  bit flag;
  always_comb flag = tag[1];
`else
  wire flag = tag[1];
`endif
  always @(posedge a iff go) answer = flag;
`endif
  always_comb begin
    z = answer;
    a = 0;
    if (go) a = 1;
    if (b) z = 0;
  end
  always_comb begin
    b = 0;
    if (kill && a) b = 1;
  end
  initial begin
    void'($value$plusargs("n=%d", n));
    #(4*n+1) $display("%0d %b%b%b%b", tag, a, b, z, answer);
    $finish(0);
  end
endmodule
