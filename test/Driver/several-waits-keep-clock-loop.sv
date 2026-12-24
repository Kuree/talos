// RUN: %talos -O2 --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s

// An initial procedure that waits for signals in more than one place has no
// generated code for the clock loop: it stays with the runtime, and the rest
// of the design keeps the loop. A wait that is reached once, `done`, and waits
// that are reached again count each event (IEEE 1800-2023 9.4.2) and read the
// values from before the nonblocking assignments of the slot (10.4.2).
// PLAN-NOT: remark:
// CHECK: done at 635, count 64
// CHECK: pairs=25 sum=1275 delayed=25 gated=25
module several_waits_keep_clock_loop;
  bit clk;
  int count;
  logic slow = 0, done = 0;
  int pairs, sum, delayed, gated;

  always #5 clk = ~clk;
  always_ff @(posedge clk) begin
    count <= count + 1;
    slow <= count[1];
    done <= count == 63;
  end
  initial forever begin
    @(posedge slow) sum += count;
    @(negedge slow) pairs++;
  end
  initial begin
    #100;
    @(posedge done) $display("done at %0t, count %0d", $time, count);
  end
  initial forever begin
    #40;
    @(slow) delayed++;
  end
  initial forever begin
    @(posedge slow);
    @(posedge clk iff slow) gated++;
  end
  initial begin
    #1012 $display("pairs=%0d sum=%0d delayed=%0d gated=%0d", pairs, sum,
                   delayed, gated);
    $finish;
  end
endmodule
