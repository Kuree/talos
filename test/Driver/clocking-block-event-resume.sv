// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.7, 14.10: a process that is resumed waits again for its
// event. A clocking block event comes in the Observed region, so a process
// that is resumed between the clocking event and the block event of a time
// step sees that block event, and one that is resumed later does not.
interface bus (input bit clock);
  clocking cb @(posedge clock);
  endclocking
endinterface

module top;
  bit clock, other, enable = 1;
  bus b(clock);
  virtual bus v = b;
  clocking cb @(posedge clock);
  endclocking
  clocking guarded @(posedge clock iff enable);
  endclocking

  process waiting[4];
  string seen[4];
  initial begin
    waiting[0] = process::self();
    forever begin
      @(cb) seen[0] = {seen[0], $sformatf(" %0t", $time)};
    end
  end
  initial begin
    waiting[1] = process::self();
    forever begin
      @(guarded) seen[1] = {seen[1], $sformatf(" %0t", $time)};
    end
  end
  initial begin
    waiting[2] = process::self();
    forever begin
      @(cb or posedge other) seen[2] = {seen[2], $sformatf(" %0t", $time)};
    end
  end
  initial begin
    waiting[3] = process::self();
    forever begin
      @(v.cb) seen[3] = {seen[3], $sformatf(" %0t", $time)};
    end
  end

  task suspend_all();
    foreach (waiting[i]) waiting[i].suspend();
  endtask
  task resume_all();
    foreach (waiting[i]) waiting[i].resume();
  endtask
  task rise();
    clock = 1;
    #0;
    #0;
  endtask

  initial begin
    // Suspended and resumed before the block event.
    #5 rise();
    suspend_all();
    #0 resume_all();
    #2 clock = 0;
    // Resumed after the time step.
    #3 rise();
    suspend_all();
    #1 resume_all();
    #1 clock = 0;
    // The whole time step passes while suspended.
    #2 suspend_all();
    #1 clock = 1;
    #1 resume_all();
    #1 clock = 0;
    // Suspended twice in a time step.
    #2 rise();
    suspend_all();
    #0 resume_all();
    #0 suspend_all();
    #0 resume_all();
    #2 clock = 0;
    // Suspended before the clocking event, resumed before the block event.
    #3 waiting[0].suspend();
    waiting[1].suspend();
    waiting[2].suspend();
    rise();
    resume_all();
    #1;
    foreach (seen[i]) $display("%0d%s", i, seen[i]);
    $finish(0);
  end
endmodule

// CHECK: 0 5 19 24
// CHECK-NEXT: 1 5 19 24
// CHECK-NEXT: 2 5 19 24
// CHECK-NEXT: 3 5 19 24
