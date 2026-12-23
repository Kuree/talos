// RUN: talos -O3 --vpi=off --dump-ir-after=materialize-native-processes --dump-ir-path=%t.bank.mlir %s && FileCheck %s --check-prefix=BANK < %t.bank.mlir
// RUN: talos -O3 --vpi=off %s -o %t.eval && %t.eval > %t.out && FileCheck %s < %t.out
// RUN: talos -O0 --execution-tier=bytecode %s -o %t.ref && %t.ref | diff -u %t.out -
// RUN: talos -O3 --two-state --vpi=off %s -o %t.two && %t.two > %t.two.out
// RUN: talos -O0 --two-state --execution-tier=bytecode %s -o %t.ref2 && %t.ref2 | diff -u %t.two.out -
// RUN: talos -O3 --vpi=off -G W=128 %s -o %t.whole && %t.whole | diff -u %t.out -
// RUN: talos -O3 --vpi=off -G W=4160 %s -o %t.large && %t.large | diff -u %t.out -

// The generated NBA barrier commits the whole-value change bank of a wide
// register whose only readers are generated change waiters. It counts the
// round trips of overwritten captures and leaves captures that change X/Z
// bits to the runtime (IEEE 1800-2023 4.6(b), 9.4.2, 10.4.2). The runtime
// commits a bank above the generated width limit.
// BANK: schedule.nba.commit {{.*}}bank = <value = @__talos_eval_nba_change_bank_{{[0-9]+}}.value
// CHECK: 0 00000000 {{x+}}
// CHECK: 368 bfb63c7c 00b700ab0112
// CHECK-NEXT: 384 79bfe904 00bf00b4010e
// CHECK-NEXT: 400 e7700768 00c700ba012a

module sub #(parameter int W = 321) (input logic clk, input logic [W-1:0] first, last, input logic sel, output logic [47:0] h);
  localparam int M = W > 130 ? 130 : W/2;
  logic [W-1:0] q;
  always_ff @(posedge clk) begin
    q <= first;
    if (sel) q <= last;
  end
  logic a, b;
  logic [1:0] e;
  logic [15:0] low = 0, middle = 0, high = 0;
  always @(q[2]) low = low + 1;
  always @(q[M]) middle = middle + 1;
  always @(q[W-1]) high = high + 1;
  always_comb a = ^q[W-2:0];
  always_comb e = q[63:62] + 2'd1;
  always_comb b = q[W-1];
  always_ff @(posedge clk) h <= {low, middle, high} ^ {a, b === 1'bz, b === 1'bx, e};
endmodule
module top #(parameter int W = 321);
  localparam int M = W > 130 ? 130 : W/2;
  logic clk = 0;
  int n = 0;
  logic sel = 0;
  logic [W-1:0] first = '0, last = '0;
  logic [47:0] h;
  int hist = 0;
  initial forever #5 clk = !clk;
  sub #(W) s(.*);
  always_ff @(posedge clk) begin
    n <= n + 1;
    sel <= n[4] | n[1];
    first <= '0; first[2] <= n[1]; first[M] <= n[2]; first[62] <= n[3];
    last <= '0; last[M] <= n[3]; last[W-1] <= (n % 70 == 55) ? 1'bz : (n % 70 == 56) ? 1'bx : n[0];
    hist <= hist * 31 + h[31:0] + h[47:32];
    if (n % 16 == 0) $display("%0d %h %h", n, hist, h);
    if (n == 400) $finish;
  end
  ap: assert property (@(posedge clk) n > 1 |=> n > 2) else $display("bad");
endmodule
