// CLAUSE: module zero drive before renba
// SINCE: 0.3.0
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// The clocking block event follows the active region set of its clocking event in the same time
// step, so a process woken by the clocking event itself and then waiting for @(cb) wakes at t=1.
// So does one waiting for the event of a block whose clocking event is an event list, and a block
// on both edges triggers its event on the rising one. A process woken by a new sample of a block
// runs after that block's event (14.13): its @(cb) waits for the next one.
// CHECK-DAG: {{^PASS$}}

module top;
 bit clk=0,clk2=0,data=0,rdy=1; time woke=0,listed=0,sampled=0; int both=0;
 clocking cb @(posedge clk); output #0 data; endclocking
 clocking cbl @(clk or clk2); endclocking
 clocking cbe @(edge clk); endclocking
 clocking cbr @(posedge clk); input rdy; endclocking
 initial begin @(cb); cb.data<=1; #0; if(data!=0) $fatal(1,"early=%0d",data); end
 initial begin @(posedge clk); @(cb); woke=$time; end
 initial begin @(clk); @(cbl); listed=$time; end
 always @(cbe) both++;
 initial begin wait(cbr.rdy); @(cbr); sampled=$time; end
 initial begin #1; clk=1; #1; if(data!=1) $fatal; if(woke!=1) $fatal(1,"@(cb) woke=%0t",woke);
  if(listed!=1) $fatal(1,"@(cbl) woke=%0t",listed); if(both!=1) $fatal(1,"@(cbe) count=%0d",both);
  if(sampled!=0) $fatal(1,"@(cbr) after its sample woke=%0t",sampled); $display("PASS"); $finish; end
endmodule
