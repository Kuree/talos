// RUN: talos --vpi=full --execution-tier=native -O3 %s -o %t
// RUN: %t | FileCheck %s

// The action block of a concurrent assertion, cover or expect may declare
// automatic variables (IEEE 1800-2023 6.21, 16.14.1, 16.17), also with VPI.
module top;
  bit clk, a = 1;
  int passed, covered, failed, inside_process, expected;
  assert property (@(posedge clk) a) begin
    automatic int v; v = 3; passed += v;
  end else begin
    automatic int v; v = 5; failed += v;
  end
  // The default report of a failure runs no action block.
  assert property (@(posedge clk) 1) begin
    automatic int v; v = 1; passed += v;
  end
  cover property (@(posedge clk) a) begin
    automatic int v; v = 2; covered += v;
  end
  always @(posedge clk)
    assert property (a) begin
      int v; v = 7; inside_process += v;
    end else begin
      int v; v = 100; inside_process += v;
    end
  initial
    expect (@(posedge clk) a) begin
      int v; v = 9; expected += v;
    end
  initial begin
    repeat (2) begin #5 clk = 1; #5 clk = 0; end
    a = 0;
    #5 clk = 1;
    // CHECK: 9 4 5 114 9
    #5 $display("%0d %0d %0d %0d %0d", passed, covered, failed,
                inside_process, expected);
    $finish(0);
  end
endmodule
