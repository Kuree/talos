// RUN: %talos -O2 --vpi=off --debug-check-wakeups %s -o %t && %t | FileCheck %s
// RUN: %talos -O2 --vpi=off --debug-check-wakeups --execution-tier=bytecode %s -o %t.bytecode && %t.bytecode | FileCheck %s

// --debug-check-wakeups accepts every kind of signal wait that has a
// deliverer: generated and runtime ones, conditions, dynamic selects and
// virtual interfaces (IEEE 1800-2023 9.4.2, 9.4.3, 25.9). The unit test
// WakeupCheckReportsMissingDelivererAndLostChange has the waits it reports.
interface bus(input bit clk);
  logic ready = 0;
endinterface

module debug_check_wakeups;
  bit clk = 0;
  logic [3:0] count = 0, slots[2] = '{0, 0};
  int index = 0;
  bus b(clk);
  virtual bus present = b;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(count) slots[count[0]] = count;
  always @(posedge clk iff count == 3) b.ready <= 1;
  initial begin
    @(slots[index]) $display("slot %0d at %0t", slots[index], $time);
    @(posedge present.ready) $display("ready at %0t", $time);
    wait (count == 6) $display("six at %0t", $time);
    fork
      @(negedge clk);
      #1000;
    join_any
    disable fork;
    $display("negedge at %0t", $time);
    $finish;
  end
  // CHECK: slot 2 at 15
  // CHECK-NEXT: ready at 35
  // CHECK-NEXT: six at 55
  // CHECK-NEXT: negedge at 60
endmodule
