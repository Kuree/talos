// CLAUSE: global clock
// SINCE: 0.3.0
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// $global_clock names the event expression of the global clocking, so a wait on it resumes with the
// posedge, before the NBA update (also 16.5.2); a wait on the block name resumes after Observed (14.10).
// CHECK-DAG: {{^PASS$}}

module top;bit clk=0;int q=0,g=-1,b=-1;global clocking gc@(posedge clk);endclocking
always @(posedge clk) q<=1;initial #1 clk=1;initial begin @($global_clock);g=q;end initial begin @(gc);b=q;end
initial begin @($global_clock);if($time!=1)$fatal(1,"global clock event");#1;if(g!=0||b!=1)$fatal(1,"g=%0d b=%0d",g,b);$display("PASS");$finish;end endmodule
