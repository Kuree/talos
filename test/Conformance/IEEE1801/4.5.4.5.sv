// CLAUSE: Supply net/supply set connections
// REQUIRES: upf
// SINCE: 0.3.0
// Pins: a set function, its associated net and the connected pin expose
// one electrical value (IEEE 1801-2018 4.5.4.5, upf.txt:1948-1951,2168-2170).
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --upf %S/Inputs/4.5.4.5/design.upf -O3 --execution-tier=%tier %s -o %t.exe
// RUN: %t.exe
// CHECK: /top/VDD FULL_ON 700000
// CHECK-NEXT: /top/CORE.power FULL_ON 700000
// CHECK-NEXT: pin FULL_ON 700000

module macro((* UPF_pg_type="primary_power" *) input var UPF::supply_net_type vddp,(* UPF_pg_type="primary_ground" *) input var UPF::supply_net_type vssp,output wire q);assign q=1;endmodule
module top;
import UPF::*;
wire q;macro dut(.q(q));
function automatic void show(string name);
upfSupplyTypeT s=get_supply_value(name);
$display("%s %s %0d",name,s.state.name(),s.voltage);
endfunction
initial begin
void'(supply_on("/top/CORE.power",0.7));
#1;
show("/top/VDD");
show("/top/CORE.power");
$display("pin %s %0d",dut.vddp.state.name(),dut.vddp.voltage);
$finish;
end
endmodule
