// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.11 and 16.17 (lrm-2023.txt:28568–28576,
// 32694–32705) schedule match calls in source order with sampled arguments
// while the one-shot expect continues evaluating subsequent ages.
module top;
  bit clk, ready = 1;
  int data = 2;
  int tally, plain_passes;
  always #1 clk = ~clk;

  function automatic void append(int digit);
    tally = 10*tally + digit;
  endfunction

  sequence with_calls;
    (ready, append(data), append(4)) ##1 ready;
  endsequence

  initial #1 data = 9;

  initial begin
    expect (@(posedge clk) with_calls);
    expect (@(posedge clk) ready ##1 ready) plain_passes++;
    $display("ordered=%0d plain=%0d", tally, plain_passes);
    $finish;
  end
endmodule

// CHECK: ordered=24 plain=1
