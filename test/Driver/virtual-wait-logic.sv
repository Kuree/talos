// RUN: talos -O3 --compile-threads=1 --vpi=off --dump-ir-after=talos-sim-specialize-waits --dump-ir-path=%t.mlir %s -o %t
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.2.3. The first 0 to X is masked.
// X to 1 and 0 to Z both count. Z to X does not.
// IR: simulation.suspend.edge_iff posedge
// IR-SAME: !simulation.net<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>
// IR: simulation.suspend.edge_iff negedge
// IR-SAME: !simulation.ref<!simulation.logic<1>>, !simulation.net<!simulation.logic<1>>
// CHECK: rise 4
// CHECK-NEXT: fall 5
// CHECK-NEXT: rise 8
// CHECK-NEXT: fall 11
interface Bus(input wire clk, input var logic en);
  logic data;
endinterface
module top;
  logic a = 0, b = 1'bz, gate = 1'bx;
  wire clock;
  assign clock = a;
  assign clock = b;
  Bus bus(clock, gate);
  class Monitor;
    virtual Bus v;
    function new(); v = bus; endfunction
    task run();
      repeat (2) begin
        @(posedge v.clk iff v.en);
        $display("rise %0t", $time);
        @(negedge v.data iff v.clk);
        $display("fall %0t", $time);
      end
    endtask
  endclass
  Monitor m = new;
  initial m.run();
  initial begin
    bus.data = 1;
    #2 b = 1;
    #1 gate = 1;
    #1 a = 1;
    #1 bus.data = 1'bx;
    #1 begin a = 0; b = 1'bz; end
    #1 bus.data = 1;
    #1 a = 1'bz;
    #1 a = 1'bx;
    #1 force clock = 1;
    #1 bus.data = 1'bz;
    #1 release clock;
    #1 $finish;
  end
endmodule
