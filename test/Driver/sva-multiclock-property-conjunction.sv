// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.13.2 (lrm-2023.txt:30441–30469) evaluates each
// conjunct at its own first occurrence strictly after the antecedent match.
// Under 16.12.2 (28848–28856), a silent conjunct has no finite prefix
// ruling out a match, so it succeeds weakly at the end of the run.
module top;
  bit source, left_clk, right_clk, request = 1, left = 1, right = 1;
  bit ending;
  int hits, failures, plain;
  joined: assert property (
    @(posedge source) request |=> (@(posedge left_clk) left)
                                  and (@(posedge right_clk) right))
    begin
      hits++;
      if (ending)
        $display("end hits=%0d failures=%0d plain=%0d", hits, failures, plain);
    end else failures++;
  cover property (@(posedge source) request ##1 @(posedge left_clk) left)
    plain++;

  initial begin
    // An occurrence in the starting cohort is not eligible for either branch.
    #1 source = 1; left_clk = 1; right_clk = 1;
    #1 $display("at source hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);
    left_clk = 0; right_clk = 0;
    #1 left_clk = 1;
    #1 $display("left only hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);
    #1 right_clk = 1;
    #1 $display("joined hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);

    source = 0; left_clk = 0; right_clk = 0; right = 0;
    #1 source = 1;
    #1 right_clk = 1;
    #1 $display("right fails hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);
    #1 left_clk = 1;
    #1 $display("left after failure hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);

    source = 0; left_clk = 0; right_clk = 0; left = 0;
    #1 source = 1;
    #1 left_clk = 1; right_clk = 1;
    #1 $display("both fail hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);

    source = 0; left_clk = 0; right_clk = 0; left = 1;
    #1 source = 1;
    #1 left_clk = 1;
    #1 right_clk = 1;
    #1 $display("late right fail hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);

    source = 0; left_clk = 0; right_clk = 0; right = 1;
    #1 source = 1;
    #1 left_clk = 1; right_clk = 1;
    #1 $display("both match hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);

    // Two older attempts have already matched the left conjunct. At the
    // shared cohort they succeed, while the newer attempt fails on the left.
    source = 0; left_clk = 0; right_clk = 0;
    #1 source = 1;
    #1 source = 0;
    #1 source = 1;
    #1 left_clk = 1;
    #1 source = 0; left_clk = 0; left = 0;
    #1 source = 1;
    #1 left_clk = 1; right_clk = 1;
    #1 $display("overlap hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);

    source = 0; left_clk = 0; right_clk = 0; left = 1;
    #1 source = 1;
    #1 left_clk = 1;
    #1 $display("before finish hits=%0d failures=%0d plain=%0d",
                 hits, failures, plain);
    ending = 1;
    $finish;
  end
endmodule

// CHECK: at source hits=0 failures=0 plain=0
// CHECK-NEXT: left only hits=0 failures=0 plain=1
// CHECK-NEXT: joined hits=1 failures=0 plain=1
// CHECK-NEXT: right fails hits=1 failures=1 plain=1
// CHECK-NEXT: left after failure hits=1 failures=1 plain=2
// CHECK-NEXT: both fail hits=1 failures=2 plain=2
// CHECK-NEXT: late right fail hits=1 failures=3 plain=3
// CHECK-NEXT: both match hits=2 failures=3 plain=4
// CHECK-NEXT: overlap hits=4 failures=4 plain=6
// CHECK-NEXT: before finish hits=4 failures=4 plain=7
// CHECK-NEXT: end hits=5 failures=4 plain=7
// CHECK-NOT: end hits=
