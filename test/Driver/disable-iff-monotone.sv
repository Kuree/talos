// RUN: talos -O3 --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=MERGE
// RUN: %t | FileCheck %s
// RUN: talos -O3 --two-state --mlir-timing %s -o %t.two 2>&1 | FileCheck %s --check-prefix=MERGE
// RUN: %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full --mlir-timing %s -o %t.full 2>&1 | FileCheck %s --check-prefix=FULL
// RUN: %t.full | FileCheck %s

// Each bank admits one order for all its guards. The two guards of pair
// need opposite orders. Going from 01 to 10 must cancel exactly one of
// their attempts, even if neither endpoint disables it (4.7, 4.9.1, 16.12).
// MERGE: talos coalesce-drivers: candidates=18 merged=16
// FULL: talos coalesce-drivers: candidates=18 merged=12
// CHECK: 0 0 0 0 1 0
module top;
  bit clk, request, ok = 1, armed = 1;
  bit [3:0] en = '1, v;
  wire [3:0] low, high, copies;
  wire [1:0] pair;
  int a, b, c, d, e, f, g;
  for (genvar i = 0; i < 4; i++) begin
    assign low[i] = ~(request & en[i]);
    assign v[i] = request & en[i];
    assign high[i] = request & en[i];
    assign copies[i] = request;
  end
  assign pair[0] = !request;
  assign pair[1] = request;
  always #3 clk = !clk;
  assert property (@(posedge clk) disable iff (~|low) 1 |=> 0) else a++;
  assert property (@(posedge clk) disable iff (&v) 1 |=> 0) else b++;
  assert property (@(posedge clk) disable iff ((&high) && ok) 1 |=> 0) else c++;
  assert property (@(posedge clk) disable iff (ok && (|copies)) 1 |=> 0) else d++;
  assert property (@(posedge clk) disable iff (&pair) 1 |=> 0) else e++;
  assert property (@(posedge clk) disable iff (~|pair) 1 |=> 0) else f++;
  assert property (@(posedge clk) disable iff (armed && ((&high) && ok)) 1 |=> 0) else g++;
  initial begin
    #5 request = 1;
    #6 $display("%0d %0d %0d %0d %0d %0d", a, b, c, d, e+f, g);
    $finish(0);
  end
endmodule
