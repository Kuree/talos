// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.9.4 (lrm-2023.txt:27142–27145, 27162–27169)
// follows qualified global clock occurrences. A raw edge can update an
// explicit unqualified history without updating the global history.
module top;
  bit gclk, observed, enabled = 1;
  logic data = 0, qualified, raw;
  global clocking @(posedge gclk iff enabled); endclocking
  always @(posedge observed) begin
    qualified = $past_gclk(data);
    raw = $past(data, 1, , @(posedge gclk));
  end

  initial begin
    #1 data = 1;
    #1 gclk = 1;
    #1 gclk = 0; enabled = 0; data = 0;
    #1 gclk = 1;
    #1 observed = 1;
    #1 $display("qualified=%0d raw=%0d", qualified, raw);
    $finish;
  end
endmodule

// CHECK: qualified=1 raw=0
