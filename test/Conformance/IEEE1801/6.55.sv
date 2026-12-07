// CLAUSE: sim_assertion_control
// REQUIRES: upf
// SINCE: 0.3.0
// IEEE 1801-2018 6.55 (upf.txt:12184–12196,12217–12230) suspends
// assertions in the selected instance while its expression is true. The
// assertion also skips a deliberately failing check with power still on.
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/6.55/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK: on fails=0
// CHECK: end fails=0
// CHECK-NEXT: paused fails=0
// CHECK-NEXT: resumed fails=1

module leaf(input logic clk,bad,output wire q,output int fails);
assign q=1;
initial fails=0;
always @(posedge clk) assert(q===1'b1 && !bad) else fails++;
endmodule
module top;
import UPF::*;
logic clk=0,off=0,bad=0;wire q;int fails;leaf dut(clk,bad,q,fails);
task automatic tick;clk=1;#1;clk=0;#1;endtask
initial begin
void'(supply_on("/top/VDD"));void'(supply_on("/top/VSS",0.0));
#1;tick;$display("on fails=%0d",fails);
off=1;void'(supply_off("/top/VDD"));#1;tick;tick;
void'(supply_on("/top/VDD"));void'(supply_on("/top/VSS",0.0));off=0;#1;tick;$display("end fails=%0d",fails);
bad=1;off=1;#1;tick;$display("paused fails=%0d",fails);
off=0;#1;tick;$display("resumed fails=%0d",fails);
$finish;
end
endmodule
