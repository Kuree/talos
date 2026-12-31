// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 11.4.5, 16.5.1: a concurrent assertion compares the sampled
// values of whole unpacked arrays, also with X and Z bits and with ranges that
// count in opposite directions.
module top;
  bit clk;
  int n;
  int a[64], b[64];
  logic [7:0] la[16], lb[16];
  int asc[0:15], desc[15:0];
  int eq_pass, eq_fail, logic_eq_fail, case_eq_pass, range_pass;

  always #5 clk = !clk;

  always_ff @(posedge clk) begin
    n <= n + 1;
    a[n % 64] <= n + 1;
    b[n % 64] <= (n == 2) ? 999 : (n + 1);
    for (int i = 0; i < 16; i++) begin
      la[i] <= (n == 1 && i == 5) ? 8'hxx : 8'(i + n);
      lb[i] <= 8'(i + n);
      asc[i] <= i + n;
      desc[15 - i] <= i + n;
    end
  end

  assert property (@(posedge clk) a == b) eq_pass++; else eq_fail++;
  assert property (@(posedge clk) la == lb) else logic_eq_fail++;
  assert property (@(posedge clk) la === la) case_eq_pass++;
  assert property (@(posedge clk) asc == desc) range_pass++;

  initial begin
    #48;
    $display("eq=%0d/%0d logic_fail=%0d case=%0d range=%0d",
             eq_pass, eq_fail, logic_eq_fail, case_eq_pass, range_pass);
    $finish(0);
  end
endmodule

// CHECK: eq=3/2 logic_fail=2 case=5 range=5
