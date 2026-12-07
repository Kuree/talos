// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.9.2 and 16.14.3 (lrm-2023.txt:26022–26027,
// 31246–31252) permit overlapping windows and one property hit per attempt.
module top;
  bit clk, a = 1, b, c, d = 1, e = 1, f = 1;
  int window_hits, fixed_hits, large_pass, large_fail, short_pass, short_fail;
  bit launch = 1, accept_second, accept_third;
  always #1 clk = ~clk;
  cover property (@(posedge clk) a ##[1:4] b ##[1:4] c ##[1:4] d
      ##[1:4] e ##[1:4] f) window_hits++;
  cover property (@(posedge clk) a ##1 f) fixed_hits++;
  // The sources at t=1 and t=3 overlap. Only the first can use the
  // second-term match at t=3 and the last third-term opportunity at t=11.
  // The constantly true final term admits another endpoint at t=19,
  // after the first successful endpoint at t=17.
  windowed: assert property (@(posedge clk)
    launch ##[1:4] accept_second ##[1:4] accept_third
      ##[1:4] d ##[1:4] e ##[1:4] f) begin
    if (++large_pass != 1) $fatal(1, "duplicate large pass");
    $display("large pass time=%0d count=%0d", $time, large_pass);
  end else begin
    if (++large_fail != 1) $fatal(1, "duplicate large fail");
    $display("large fail time=%0d count=%0d", $time, large_fail);
  end

  // Only the first delay has a range here. The other fixed delays select
  // the same earliest endpoint on this waveform, with four exact traces.
  reference: assert property (@(posedge clk)
    launch ##[1:4] accept_second ##4 accept_third ##1 d ##1 e ##1 f) begin
    if (++short_pass != 1) $fatal(1, "duplicate reference pass");
    $display("reference pass time=%0d count=%0d", $time, short_pass);
  end else begin
    if (++short_fail != 1) $fatal(1, "duplicate reference fail");
    $display("reference fail time=%0d count=%0d", $time, short_fail);
  end

  initial begin
    #2 accept_second = 1;
    #2 accept_second = 0;
    $assertoff(0, windowed, reference);
    #6 accept_third = 1;
    #2 accept_third = 0;
  end

  initial begin
    #2 a = 0; b = 1;
    #2 b = 0;
    #4 b = 1;
    #2 b = 0;
    #2 $display("before window=%0d fixed=%0d", window_hits, fixed_hits);
    // Only the second b can reach c on the last clock of its window.
    #4 c = 1;
    #24 $display("after window=%0d fixed=%0d", window_hits, fixed_hits);
    $finish;
  end
endmodule

// CHECK-DAG: large fail time=11 count=1
// CHECK-DAG: reference fail time=11 count=1
// CHECK: before window=0 fixed=1
// CHECK-DAG: large pass time=17 count=1
// CHECK-DAG: reference pass time=17 count=1
// CHECK: after window=1 fixed=1
