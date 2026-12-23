// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.7, 14.10: what occurs while a process is suspended does not
// change what it waits for. A process that is resumed before the Observed
// region of a time step sees the clocking block event of that step, whether
// the clocking event occurred before or during the suspension, and whether
// another event of its list occurred. One that is resumed later does not.
module top;
  bit clock, other, enable = 1;
  int edges;
  clocking cb @(posedge clock);
  endclocking
  always @(posedge clock) edges <= edges + 1;

  process waiting[3];
  string seen[3];
  initial begin
    waiting[0] = process::self();
    forever @(cb) seen[0] = {seen[0], $sformatf(" %0t:%0d", $time, edges)};
  end
  initial begin
    waiting[1] = process::self();
    forever
      @(cb iff enable) seen[1] = {seen[1], $sformatf(" %0t:%0d", $time, edges)};
  end
  initial begin
    waiting[2] = process::self();
    forever
      @(cb or posedge other)
        seen[2] = {seen[2], $sformatf(" %0t:%0d", $time, edges)};
  end

  task settle();
    #0;
    #0;
  endtask
  task suspend_all();
    foreach (waiting[i]) waiting[i].suspend();
    settle();
  endtask
  task resume_all();
    foreach (waiting[i]) waiting[i].resume();
    settle();
  endtask
  task low();
    #1 clock = 0;
    other = 0;
    #1;
  endtask

  initial begin
    // The other event occurs while they are suspended, after the clock.
    #10 clock = 1;
    settle();
    suspend_all();
    other = 1;
    settle();
    resume_all();
    low();
    // Before the clock.
    #8 suspend_all();
    other = 1;
    settle();
    clock = 1;
    settle();
    resume_all();
    low();
    // Before they are suspended, in the same activation.
    #8 clock = 1;
    settle();
    other = 1;
    suspend_all();
    resume_all();
    low();
    // The condition is false until they are resumed.
    #8 enable = 0;
    clock = 1;
    settle();
    suspend_all();
    enable = 1;
    resume_all();
    low();
    // They miss both events.
    #8 suspend_all();
    clock = 1;
    other = 1;
    #1 resume_all();
    low();
    // Suspended across the block event, then resumed.
    #7 clock = 1;
    settle();
    suspend_all();
    #1 resume_all();
    low();
    // They wait as before.
    #7 clock = 1;
    #1;
    foreach (seen[i]) $display("%0d%s", i, seen[i]);
    $finish(0);
  end
endmodule

// CHECK: 0 10:1 20:2 30:3 40:4 70:7
// CHECK-NEXT: 1 10:1 20:2 30:3 40:4 70:7
// CHECK-NEXT: 2 10:1 20:2 30:3 40:4 70:7
