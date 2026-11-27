// CLAUSE: virtual clocking
// SINCE: 0.3.0
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// A zero-skew drive executed in the time step of its clocking event matures in that step (14.16),
// also through a virtual interface, whose clock is not known statically.
// CHECK-DAG: {{^PASS$}}

interface I(input logic clk);logic data=1;int o;clocking cb@(posedge clk);input data;output o;endclocking modport M(clocking cb);endinterface
module top;logic clk;I i(clk);virtual I v;
initial begin @(posedge clk);v.cb.o<=3;end
initial begin v=i;#1;clk=1;#1;if(v.cb.data!==1)$fatal;if(i.o!=3)$fatal(1,"drive o=%0d",i.o);$display("PASS");$finish;end endmodule
