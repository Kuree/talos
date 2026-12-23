// A process of a fork that waits for the clocking block event of the time step
// in which the clocking event woke it, or else for the next one, resumes at
// that event (IEEE 1800-2023 9.3.2, 14.10).

// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

module top;
  bit clock, other, enable = 1;
  clocking cb @(posedge clock);
  endclocking
  string seen[2];
  process parent;
  initial forever begin
    parent = process::self();
    fork
      @(cb);
      @(posedge other);
    join_any
    disable fork;
    seen[0] = {seen[0], $sformatf(" %0t", $time)};
  end
  initial forever begin
    fork
      begin
        @(posedge clock);
        @(cb iff enable);
      end
      @(posedge other);
    join_any
    disable fork;
    seen[1] = {seen[1], $sformatf(" %0t", $time)};
  end
  initial begin
    #5 clock = 1;
    #5 clock = 0;
    // The parent waits for its fork; its suspension changes nothing here, but
    // the waits must be ones that a suspended process can enter again.
    #1 parent.suspend();
    #1 parent.resume();
    #3 other = 1;
    #5 clock = 1;
    #1 foreach (seen[i]) $display("%0d%s", i, seen[i]);
    $finish;
  end
endmodule

// CHECK: 0 5 15 20{{$}}
// CHECK-NEXT: 1 5 15 20{{$}}
