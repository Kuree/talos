// RUN: %talos -O3 --vpi=off --native-scheduler=eval --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O0 --native-scheduler=generic %s -o %t.generic && %t.generic | FileCheck %s
// RUN: %talos -O3 --vpi=read --debug-check-wakeups %s -o %t.check && %t.check | FileCheck %s
// RUN: %talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The outer edge at 15, 35, ... occurs during the inner wait. Its NBA
// wakes that wait in the same slot. A zero delay still sees the previous
// count (IEEE 1800-2023 9.2.2.1, 9.4.2, 4.4.2.3-4, 4.5).
// PLAN-NOT: remark:
// CHECK: entries=5 sum=20 resumed=5 seen=10
module always_runtime_waits;
  bit clk, phase;
  int count, entries, sum, resumed, sample, seen;
  initial forever #5 clk = ~clk;
  always @(posedge clk) begin
    count <= count + 1;
    phase <= !phase;
  end
  always @(posedge clk) begin
    entries++;
    #0 sum += count;
    @(negedge phase);
    resumed++;
    sample <= count;
  end
  always @(sample) seen = sample;
  initial begin
    #98 $display("entries=%0d sum=%0d resumed=%0d seen=%0d",
                 entries, sum, resumed, seen);
    $finish;
  end
endmodule
