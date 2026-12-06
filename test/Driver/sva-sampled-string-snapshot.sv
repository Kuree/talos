// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.5.1 and 16.9.3 (lrm-2023.txt:25521–25525,
// 26873–26885, 26899) read the static string's Preponed value even when a
// process overwrites it after the edge in the same time slot.
module top;
  bit clk;
  int n = 4, clocked_hits, clocked_after, other_hits;
  string text, other;
  cover property (@(posedge clk) text == "before-4") clocked_hits++;
  cover property (@(posedge clk) text == "after-4") clocked_after++;
  cover property (@(posedge clk) other == "clock-only-before-4") other_hits++;

  initial begin
    text = $sformatf("before-%0d", n);
    other = $sformatf("clock-only-before-%0d", n);
    #1 clk = 1;
    text = $sformatf("after-%0d", n);
    other = $sformatf("clock-only-after-%0d", n);
    n = 9;
    for (int i = 0; i < 8; i++) begin
      string scratch;
      scratch = $sformatf("discard-%0d", i);
    end
    $display("sampled=%s current=%s number=%0d", $sampled(text), text,
             $sampled(n));
    #1 $display("clocked=%0d after=%0d clock-only=%0d", clocked_hits,
                clocked_after, other_hits);
    $finish;
  end
endmodule

// CHECK: sampled=before-4 current=after-4 number=4
// CHECK-NEXT: clocked=1 after=0 clock-only=1
