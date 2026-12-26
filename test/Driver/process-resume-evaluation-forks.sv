// RUN: talos -O1 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.7: a process that is resumed waits for its event
// from then on, so the expression is evaluated again. That can start
// processes, for which the scheduler moves its table of processes. Each
// resumption here starts more of them, to move tables of several sizes.
module top;
  bit s;
  int calls;
  process waiter;
  function automatic bit sample(bit value);
    calls++;
    repeat (700) fork #100; join_none
    return value;
  endfunction

  initial begin
    waiter = process::self();
    @(posedge sample(s)) $display("edge at %0t", $time);
  end

  initial begin
    repeat (8) begin
      #1 waiter.suspend();
      calls = 0;
      #1 waiter.resume();
      $display("evaluated again: %b", calls != 0);
    end
    #1 s = 1;
    #1 $display("end at %0t", $time);
  end
endmodule

// CHECK-COUNT-8: evaluated again: 1
// CHECK-NEXT: edge at 17
// CHECK-NEXT: end at 18
