// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.7, 21.2.3: a process that finishes changes the value of a
// $monitor argument that names its status. The scheduler evaluates the
// argument then, which creates strings, while no process runs.
module top;
  process worker, waiting;
  int value;

  function automatic string describe(process p);
    if (p == null) return "no process";
    return {"status is ", p.status().name()};
  endfunction

  initial begin
    $monitor("%0t %0d %s", $time, value, describe(worker));
    fork begin
      worker = process::self();
      #1;
    end join_none
    #3 value = 1;
    #1 $finish(0);
  end

  // The same for a wait statement.
  initial begin
    fork begin
      waiting = process::self();
      #2;
    end join_none
    #1 wait (describe(waiting) == "status is FINISHED");
    $display("%0t waited", $time);
  end
endmodule

// CHECK: 0 0 status is WAITING
// CHECK-NEXT: 1 0 status is FINISHED
// CHECK-NEXT: 2 waited
// CHECK-NEXT: 3 1 status is FINISHED
