// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.12.8 (lrm-2023.txt:29220–29225) compares the verdicts
// of the whole sequence properties. An iff succeeds on two false results too.
module top;
  bit clk, a = 1, b, c = 1, d;
  int temporal_hits, named_hits, boolean_hits;
  bit end_clk, early_start = 1, late_start = 1, early_value = 1, late_value;
  int different_hits, repeated_hits, wrapped_hits;
  sequence left_sequence; a ##1 b; endsequence
  sequence right_sequence; c ##1 d; endsequence
  always #1 clk = ~clk;
  cover property (@(posedge clk) (a ##1 b) iff (c ##1 d)) temporal_hits++;
  cover property (@(posedge clk) left_sequence iff right_sequence) named_hits++;
  cover property (@(posedge clk) b iff d) boolean_hits++;

  different: cover property (@(posedge end_clk)
    (early_start ##1 early_value) iff (late_start ##2 late_value))
    different_hits++;
  repeated: cover property (@(posedge end_clk) early_start[*2] iff early_value)
    repeated_hits++;
  wrapped: cover property (@(posedge end_clk)
    strong(early_start ##1 early_value) iff weak(late_start ##2 late_value))
    wrapped_hits++;

  initial begin
    #1 end_clk = 1;
    #1 end_clk = 0;
    $assertoff(0, different, repeated, wrapped);
    #1 end_clk = 1;
    #1 $display("first endpoint different=%0d repeated=%0d wrapped=%0d",
                 different_hits, repeated_hits, wrapped_hits);
    end_clk = 0; late_value = 1;
    #1 end_clk = 1;
    #1 $display("later endpoint different=%0d repeated=%0d wrapped=%0d",
                 different_hits, repeated_hits, wrapped_hits);
    end_clk = 0;
    $asserton(0, different, repeated, wrapped);
    #1 end_clk = 1;
    #1 end_clk = 0;
    $assertoff(0, different, repeated, wrapped);
    #1 end_clk = 1;
    #1 end_clk = 0; late_value = 0;
    #1 end_clk = 1;
    #1 $display("late mismatch different=%0d repeated=%0d wrapped=%0d",
                 different_hits, repeated_hits, wrapped_hits);
  end

  initial begin
    #2 b = 1; d = 1;
    #2 b = 0; d = 0;
    #2 b = 1;
    #2 $display("temporal=%0d named=%0d boolean=%0d",
                temporal_hits, named_hits, boolean_hits);
    #5 $finish;
  end
endmodule

// CHECK: first endpoint different=0 repeated=1 wrapped=0
// CHECK-NEXT: later endpoint different=1 repeated=1 wrapped=1
// CHECK-NEXT: temporal=2 named=2 boolean=3
// CHECK-NEXT: late mismatch different=1 repeated=2 wrapped=1
