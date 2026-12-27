// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-range-sync-probe.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --debug-check-wakeups --vpi=read %s %t.so -o %t.read
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.read +show=clk,q,in,n 2>&1 | FileCheck %s --check-prefix=READ
// RUN: talos -O3 --two-state --debug-check-wakeups --vpi=full %s %t.so -o %t.full
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.full +mutate +show=clk,q,in,n 2>&1 | FileCheck %s --check-prefix=PUT

// A callback reads after each commit. The disable condition reads current
// state (IEEE 1800-2023 16.12). One whole copy at install and one on the
// first VPI mutation suffice, including the coordinator's nested callbacks.
// `rst` is true from 25 to 35: the attempts from 15 and 25 are disabled.
// READ-DAG: vpi t=16 clk=1 q=01 in=00 n=00000002
// READ-DAG: vpi t=66 clk=1 q=06 in=00 n=00000007
// READ-DAG: done 7 4 06 ace10006
// READ-DAG: talos-range-sync ranged={{[1-9][0-9]*}} whole=1 open=0 overflow=0
// PUT-DAG: put in=5a
// PUT-DAG: vpi t=16 clk=1 q=5b in=5a n=00000002
// PUT-DAG: vpi t=66 clk=1 q=5c in=5a n=00000007
// PUT-DAG: done 7 4 5c ace15a06
// PUT-DAG: talos-range-sync ranged={{[1-9][0-9]*}} whole=2 open=0 overflow=0

module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk, rst;
  logic [7:0] in = 0, q = 0;
  logic [31:0] mem [0:32767];
  int n, hits;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    n <= n + 1;
    mem[31+n] <= {16'hace1, in, 8'(n)};
    q <= in ^ 8'(n);
    rst <= n == 2;
  end
  assert property (@(posedge clk) disable iff (rst) 1 |=> n >= 0) hits++;
  initial begin
    #69;
    $display("done %0d %0d %h %h", n, hits, q, mem[37]);
    $finish;
  end
endmodule
