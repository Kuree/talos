// RUN: talos -O3 --native-scheduler=auto --vpi=off %s -o %t
// RUN: %t > %t.out && FileCheck %s < %t.out
// RUN: %t --execution-tier=bytecode | diff -u %t.out -
// RUN: talos -O3 --vpi=off --compile-threads=1 --dump-ir-after=talos-sim-fuse-clocked-kernels --dump-ir-path=%t.mlir %s -o %t.dump && FileCheck %s --check-prefix=ROOTS < %t.mlir
// RUN: talos -O3 --vpi=off -emit-llvm %s -o %t.ll && FileCheck %s --check-prefix=PLANES < %t.ll
// The clock is descriptor 0, the two unrelated reset controls are 1 and 2.
// The synchronous clear has two distinct destinations. The asynchronous
// assertion edge has a separate periodically driven clock.
// ROOTS: schedule.eval.nba_reset_roots = array<i64: 1, 0, 2, 2, 1, 1024>
// PLANES-DAG: "talos.nba.reset.bit.16"="1024" "talos.nba.reset.bit.8"="-2"
// PLANES-DAG: "talos.nba.reset.bit.16"="-1024" "talos.nba.reset.bit.8"="-2"
// PLANES-DAG: "talos.nba.reset.base.bit.16"="1024" "talos.nba.reset.base.bit.8"="-2"


module native_nba_reset_layout;
  bit tick;
  logic p, n, take;
  logic [7:0] d, a, b, c, e;
  logic reset;
  logic [7:0] selected, first, second;
  logic [7:0] high_clear[2], low_clear[2];
  // A data mux with a suggestive signal name and the edge's own clock do
  // not independently identify a deasserted reset level.
  always_ff @(posedge tick)
    if (reset) selected <= a; else selected <= b;
  always_ff @(posedge tick)
    if (tick) first <= 1; else first <= c;
  always_ff @(posedge tick)
    if (tick) second <= 2; else second <= e;
  // Both levels of this selector initialize independent registers. Even
  // though each level has two destinations, neither is a global reset hint.
  for (genvar i = 0; i < 2; ++i) begin
    always_ff @(posedge tick)
      if (reset) high_clear[i] <= '0; else high_clear[i] <= d | (8'd1 << i);
    always_ff @(posedge tick)
      if (!reset) low_clear[i] <= '0; else low_clear[i] <= d | (8'd1 << i);
  end
  always #5 tick = !tick;
  always_ff @(posedge tick)
    if (p) a <= 8'h24; else if (take) a <= d;
  always_ff @(posedge tick)
    if (p) b <= 8'h69; else b <= a;
  always_ff @(posedge tick or negedge n)
    if (!n) c <= 8'h42; else c <= b;
  always_ff @(posedge tick or negedge n)
    if (!n) e <= 8'h96; else e <= c;

  task automatic edge_check(input logic hi, lo, gate,
                            input logic [7:0] data,
                            input logic [31:0] expected);
    p = hi;
    n = lo;
    take = gate;
    d = data;
    reset = data[1];
    @(posedge tick);
    #1;
    if ({a, b, c, e} !== expected || first !== 8'd1 || second !== 8'd2)
      $fatal(1, "observed %h expected %h", {a, b, c, e}, expected);
    for (int i = 0; i < 2; ++i)
      if (high_clear[i] !== ((reset === 1'b1) ? 8'b0 : (data | (8'd1 << i))) ||
          low_clear[i] !== ((reset === 1'b0) ? 8'b0 : (data | (8'd1 << i))))
        $fatal(1, "selector %b: %h %h", reset, high_clear[i], low_clear[i]);
  endtask

  initial begin
    edge_check(1, 0, 0, '0, 32'h24694296);
    edge_check(0, 1, 1, 8'hxz, 32'hxz246942);
    edge_check(1'bx, 1, 0, '1, 32'hxzxz2469);
    edge_check(1'bz, 1, 1, 8'h35, 32'h35xzxz24);
    edge_check(1, 0, 0, '1, 32'h24694296);
    $display("NBA controls and payloads OK");
    $finish;
  end
endmodule
// CHECK: NBA controls and payloads OK
