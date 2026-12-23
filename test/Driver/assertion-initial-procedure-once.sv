// RUN: talos -O3 -Wno-seq-no-match %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// An assertion in an initial procedure is reached once, so it makes one attempt,
// at the first tick of its leading clock (IEEE 1800-2023 16.14.6). A property
// `always p` there checks p at every tick, as a static assertion of p does
// (16.12.11).
module top;
  logic clk = 0, other = 0, y = 0, d = 0, off = 1;
  always #5 clk = ~clk;  // Rises at 5, 15, 25, 35 and 45.
  always #3 other = ~other;
  int n[15];
  initial cover property (@(posedge clk) !d) n[0]++;
  initial begin cover property (@(posedge clk) !d) n[1]++; end
  initial named: cover property (@(posedge clk) !d) n[2]++;
  initial begin #7 cover property (@(posedge clk) !d) n[3]++; end
  initial assert property (@(posedge clk) always !d) else n[4]++;
  initial assert property (@(posedge clk iff y) !y) else n[5]++;
  // disable iff cancels the attempt at 5, the only one.
  initial assert property (@(posedge clk) disable iff (off) 0) else n[6]++;
  initial cover property (@(posedge clk) !d ##1 @(posedge other) 1) n[7]++;
  initial cover property (@(posedge clk) s_eventually d) n[8]++;
  initial cover property (@(posedge clk) ##[1:3] d) n[9]++;
  initial cover property (@(posedge clk) !d until d) n[10]++;
  initial cover property (@(posedge clk) !d[*1:$] ##1 d) n[11]++;
  initial assert property (@(posedge clk) !d |-> ##1 d) else n[12]++;
  initial assert property (@(posedge clk) nexttime[2] !d) else n[13]++;
  // A static assertion begins an attempt at every tick; three have d.
  assert property (@(posedge clk) !d) else n[14]++;
  initial begin
    #12 y = 1; off = 0;
    #10 d = 1;
    // CHECK: '{1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 3}
    #30 $display("%0p", n);
    $finish(0);
  end
endmodule
