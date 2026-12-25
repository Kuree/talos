// RUN: talos -O2 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O2 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.7: await() returns when the process has finished, and
// status() is FINISHED from then on, also for an initial procedure that waits
// for a signal and then ends without any call into the runtime.
// CHECK: joined 5
// CHECK: end done=1 FINISHED FINISHED
module process_end_is_observed;
  bit clk, n, done;
  process change, clocks;
  always #5 clk = ~clk;
  always @(posedge clk) n <= ~n;
  initial begin
    change = process::self();
    @(n);
    done = 1;
  end
  initial begin
    clocks = process::self();
    repeat (2) @(posedge clk);
  end
  initial begin
    #1 change.await();
    $display("joined %0d", $time);
  end
  initial begin
    #36 $display("end done=%b %s %s", done, change.status().name(),
                 clocks.status().name());
    $finish(0);
  end
endmodule
