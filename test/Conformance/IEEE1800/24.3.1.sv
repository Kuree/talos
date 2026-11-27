// CLAUSE: reactive observes module nba
// SINCE: 0.3.0
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// A program resumes in the Reactive region, after the module's nonblocking update. So does a
// module task the program calls, so its @(cb) after the clocking event waits for the next one. A
// clock that the program drives changes there, and its clocking block event follows the next
// active region set (4.5, 14.10), so the program's ##0 on it resumes after the module's update of
// that edge (14.11).
// CHECK-DAG: {{^PASS$}}

program stimulus;
default clocking pcb @(posedge top.pclk); endclocking
initial begin @(posedge top.clock); if(top.data!=7) $fatal(1,"data=%0d",top.data); #1 top.pclk=1; end
initial begin time t; top.step(t); top.stepped=t; end
initial begin @(posedge top.pclk); ##0; if(top.pq!=1) $fatal(1,"##0 pq=%0d",top.pq);
  if(top.stepped!=0) $fatal(1,"task @(cb) woke=%0t",top.stepped); $display("PASS"); end
endprogram
module top; bit clock=0,pclk=0; int data=0,pq=0; time stepped=0;
clocking cb @(posedge clock); endclocking
task automatic step(output time t); @(posedge clock); @(cb); t=$time; endtask
stimulus p(); always @(posedge clock) data<=7; always @(posedge pclk) pq<=1;
initial #1 clock=1;
endmodule
