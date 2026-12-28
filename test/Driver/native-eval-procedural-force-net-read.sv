// RUN: talos -O3 --vpi=full %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// With writable VPI and a language override, the runtime resolves nets
// and preserves their drivers through release (IEEE 1800-2023 10.6.2).
// An NBA samples the wire before the counter update (10.4.2).
module native_eval_procedural_force_net_read;
  logic clk = 0;
  logic [7:0] cnt = 0, r = 0, v = 0;
  wire [7:0] w;
  assign w = cnt;
  always #5 clk = ~clk;
  always_ff @(posedge clk) cnt <= cnt + 8'd1;
  always @(posedge clk) r <= w;
  initial begin
    #13 force v = 8'd50;
    #30 release v;
  end
  initial #80 $finish;
  final $display("final cnt=%0d r=%0d v=%0d", cnt, r, v);
endmodule

// CHECK: final cnt=8 r=7 v=50
