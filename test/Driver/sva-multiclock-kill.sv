// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 20.11 (lrm-2023.txt:42070–42075, 42096–42104) preserves
// executing attempts across Off and disposes of them on Kill. Neither
// control starts new attempts until On.
module top;
  bit clk1, clk2, request = 1, ack = 1;
  bit last_clock, unused_clock;
  int selected_hits, off_hits, other_hits, kept_multi_hits, kept_single_hits;
  selected: cover property (@(posedge clk1) request ##1 @(posedge clk2) ack)
    selected_hits++;
  offed: cover property (@(posedge clk1) request ##1 @(posedge clk2) ack)
    off_hits++;
  other: cover property (@(posedge clk1) request ##1 @(posedge clk2) ack)
    other_hits++;

  // Weak attempts would pass at shutdown (LRM 28848–28855). Kill must
  // suppress those actions even when there is no later clock to clear state.
  killed_multi: assert property (@(posedge last_clock) request
                                   ##1 @(posedge unused_clock) ack)
    $fatal(1, "killed multiclock pass"); else $fatal(1, "killed multiclock fail");
  kept_multi: assert property (@(posedge last_clock) request
                                 ##1 @(posedge unused_clock) ack) begin
    if (++kept_multi_hits != 1) $fatal(1, "duplicate multiclock pass");
    $display("kept multiclock=%0d", kept_multi_hits);
  end else $fatal(1, "kept multiclock fail");
  killed_single: assert property (@(posedge last_clock) request ##1 ack)
    $fatal(1, "killed single-clock pass"); else $fatal(1, "killed single-clock fail");
  kept_single: assert property (@(posedge last_clock) request ##1 ack) begin
    if (++kept_single_hits != 1) $fatal(1, "duplicate single-clock pass");
    $display("kept single-clock=%0d", kept_single_hits);
  end else $fatal(1, "kept single-clock fail");

  initial begin
    #1 clk1 = 1;
    #1 clk1 = 0;
    $assertkill(0, selected);
    $assertoff(0, offed);
    #1 clk1 = 1;
    #1 $asserton(0, selected, offed);
    #1 clk2 = 1;
    #1 $display("first selected=%0d offed=%0d other=%0d",
                 selected_hits, off_hits, other_hits);
    clk1 = 0; clk2 = 0;
    #1 clk1 = 1;
    #1 clk2 = 1;
    #1 $display("second selected=%0d offed=%0d other=%0d",
                 selected_hits, off_hits, other_hits);
    last_clock = 1;
    #1 $assertkill(0, killed_multi, killed_single);
    #1 $finish;
  end
endmodule

// CHECK: first selected=0 offed=1 other=2
// CHECK-NEXT: second selected=1 offed=2 other=3
// CHECK-DAG: kept multiclock=1
// CHECK-DAG: kept single-clock=1
