// RUN: talos -O3 --execution-tier=native %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.7, 9.4.2.3: a process that is suspended by another one
// which the same clocking block event woke has not gone on yet, so it waits
// for the event again when it is resumed, with an iff condition as without.
interface bus(input logic clock);
  clocking cb @(posedge clock);
  endclocking
endinterface

module top;
  logic clock = 0, enable = 1;
  clocking cb @(posedge clock);
  endclocking
  bus instance_bus(clock);
  virtual bus handle = instance_bus;
  process waiting[6];
  string times[6];

  function automatic void note(int row);
    times[row] = {times[row], $sformatf(" %0t", $time)};
  endfunction

  task automatic conditional(int limit);
    @(cb iff (enable && limit == 5));
  endtask

  // The first process to wake suspends the others.
  always @(cb) begin
    if ($time == 15)
      foreach (waiting[i]) begin
        waiting[i].suspend();
        waiting[i].resume();
      end
    if ($time == 25) begin
      foreach (waiting[i]) waiting[i].suspend();
      #2 foreach (waiting[i]) waiting[i].resume();
    end
    // Resumed between the edge and the block event of a time step: that event
    // is the next one.
    if ($time == 55) begin
      foreach (waiting[i]) waiting[i].suspend();
      @(posedge clock) foreach (waiting[i]) waiting[i].resume();
    end
  end

  initial begin
    waiting[0] = process::self();
    forever begin @(cb); note(0); end
  end
  initial begin
    waiting[1] = process::self();
    forever begin @(cb iff enable); note(1); end
  end
  initial begin
    waiting[2] = process::self();
    forever begin @(handle.cb iff enable); note(2); end
  end
  initial begin
    waiting[3] = process::self();
    forever begin @(instance_bus.cb iff enable); note(3); end
  end
  initial begin
    waiting[4] = process::self();
    forever begin conditional(5); note(4); end
  end
  always begin
    waiting[5] = process::self();
    @(cb iff enable) note(5);
  end

  initial begin
    repeat (7) begin
      #5 clock = 1;
      #1 enable = $time != 36;
      #4 clock = 0;
    end
    foreach (times[i]) $display("%0d:%s", i, times[i]);
    $finish(0);
  end
endmodule

// CHECK: 0: 5 35 45 65{{$}}
// CHECK-NEXT: 1: 5 35 65{{$}}
// CHECK-NEXT: 2: 5 35 65{{$}}
// CHECK-NEXT: 3: 5 35 65{{$}}
// CHECK-NEXT: 4: 5 35 65{{$}}
// CHECK-NEXT: 5: 5 35 65{{$}}
