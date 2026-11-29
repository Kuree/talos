// RUN: talos -O3 --vpi=full %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 10.6.2, 4.5, 9.4.2: a procedural force of an unrelated
// variable keeps the generated schedule on its transient handoff route while
// it is active. A clocked owner that needs a runtime checkpoint (a string
// update) still runs at every posedge then.
module native_eval_procedural_force_checkpoint;
  logic clk = 0;
  string s = "";
  int n = 0;
  logic [3:0] other = 0;
  always #5 clk = ~clk;
  initial begin
    #13 force other = 4'h5;
    #20 release other;
  end
  always @(posedge clk) begin
    s = {s, "ab"};
    n = n + 1;
  end
  initial #105 begin
    $display("n=%0d len=%0d", n, s.len());
    $finish;
  end
endmodule

// CHECK: n=11 len=22
