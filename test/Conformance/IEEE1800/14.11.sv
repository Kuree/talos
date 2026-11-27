// CLAUSE: cycle literal default
// SINCE: 0.3.0
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// A ##0 woken by the clocking event itself, or a ##(n) with n zero, waits for the clocking block
// event, triggered in the Observed region of the same time step (14.10), so it reads the new sample.
// So does a ##0 in a task called after that wake. The event of a negedge clocking block is not the
// default (posedge) one: a ##0 after it waits.
// CHECK-DAG: {{^PASS$}}

module top;
timeunit 1ns; timeprecision 1ns;
bit clk=0; always #5 clk=~clk; int v=0, n=1; initial v=5; initial #1 n=0;
default clocking cb @(posedge clk); input v; endclocking
task automatic zero(output int r); ##0; r=cb.v; endtask
initial begin @(posedge clk); ##0; if($time!=5 || cb.v!=5) $fatal(1,"##0 t=%0t v=%0d",$time,cb.v); end
initial begin @(posedge clk); ##(n); if($time!=5 || cb.v!=5) $fatal(1,"##(n) t=%0t v=%0d",$time,cb.v); end
int r=0; initial begin @(posedge clk); zero(r); if($time!=5 || r!=5) $fatal(1,"task ##0 t=%0t v=%0d",$time,r); end
clocking cbn @(negedge clk); endclocking
initial begin @(cbn); ##0; if($time!=15) $fatal(1,"##0 after negedge t=%0t",$time); end
int cnt=0; always begin @(posedge clk); ##0; cnt++; end
initial #12 if(cnt!=1) $fatal(1,"always ##0 cnt=%0d",cnt);
initial begin
##2; if($time!=15) $fatal(1,"two cycles t=%0t",$time);
$display("PASS"); $finish;
end
initial begin #60; $fatal(1,"clocking watchdog"); end
endmodule
