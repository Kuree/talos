// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-start-shared.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=SHARED --allow-empty < %t.diag
// RUN: talos -O3 --vpi=full %s %t.so -o %t
// RUN: env TALOS_RT_VERIFY_SHARED_PUTS=1 TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=SHARED --allow-empty < %t.diag

// A cbStartOfSimulation callback runs before the first process (IEEE 1800-2023
// 38.36.3, lrm-2023.txt:74426), so its puts set the initial values and wake
// nothing. Generated code keeps the state image it shares with the
// runtime. The values at the end of time zero: an initial block starts from
// the put (from) or overwrites it (init), always_comb and a continuous
// assignment compute with it, and overwrite one of their own output. The clock
// starts high, so it rises at 10 and 20, and only a later change wakes
// always @(data). early and port are written before anything else asks for the
// state, as a client without callbacks does.
// CHECK: change data=05
// CHECK-NEXT: change unk=zz
// CHECK-NEXT: change init=07
// CHECK-NEXT: change init=03
// CHECK-NEXT: zero data=5 from=6 init=3 comb=21 net=7 unk=z copy=z reg=40 wakes=0 clk=1
// CHECK: sum=15
// CHECK: end data=9 from=6 init=3 comb=25 net=11 unk=4 copy=4 reg=54 wakes=1 clk=0
// SHARED-NOT: talos-vpi-sharing-revoked
module top(input logic [3:0] port);
  bit clk;
  logic [7:0] data, from, init, comb, copy, unk, count, early;
  wire [7:0] net = data + 8'd2;
  int wakes;
  logic [7:0] sum;
  always_comb sum = early + port;
  always #5 clk = !clk;
  initial from = data + 8'd1;
  initial init = 3;
  always_comb comb = data ^ 8'h10;
  always_comb copy = unk;
  always @(data) wakes++;
  always_ff @(posedge clk) count <= count + data;
  initial begin
    #1 $display("zero data=%0d from=%0d init=%0d comb=%0d net=%0d unk=%0d copy=%0d reg=%0d wakes=%0d clk=%0d",
                data, from, init, comb, net, unk, copy, count, wakes, clk);
    #11 data = 9;
    unk = 4;
  end
  final $display("sum=%0d", sum);
  final $display("end data=%0d from=%0d init=%0d comb=%0d net=%0d unk=%0d copy=%0d reg=%0d wakes=%0d clk=%0d",
                 data, from, init, comb, net, unk, copy, count, wakes, clk);
  initial #27 $finish;
endmodule
