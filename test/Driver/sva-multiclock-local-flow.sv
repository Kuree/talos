// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.13.7 (lrm-2023.txt:30969–30982) initializes
// local variables at the leading clock. Each handoff retains its own values.
module top;
  bit clk1, clk2, request = 1;
  int data = 7, local_hits, plain_hits;
  property captured;
    int saved;
    @(posedge clk1) (request, saved = data) ##1 @(posedge clk2) saved == data;
  endproperty
  cover property (captured) local_hits++;
  cover property (@(posedge clk1) request ##1 @(posedge clk2) 1) plain_hits++;

  initial begin
    #1 clk1 = 1;
    #1 clk1 = 0; data = 11;
    #1 clk1 = 1;
    #1 clk1 = 0; data = 13;
    #1 clk1 = 1;
    #1 clk1 = 0; request = 0; data = 11;
    #1 clk2 = 1;
    #1 $display("first local=%0d plain=%0d", local_hits, plain_hits);
    clk2 = 0; data = 7;
    #1 clk2 = 1;
    #1 $display("second local=%0d plain=%0d", local_hits, plain_hits);
    $finish;
  end
endmodule

// CHECK: first local=1 plain=3
// CHECK-NEXT: second local=1 plain=3
