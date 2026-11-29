// RUN: talos -O3 --vpi=full %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 10.6.2, 10.4.2: with a procedural force anywhere in the
// design, no net has a direct-state certificate, so generated evaluators that
// read a net or drive one (a continuous assignment reads the net it drives)
// keep those accesses on the runtime's planes. The design compiles and an NBA
// of the net's value commits as on every other route.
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
