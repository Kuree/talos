// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.7: a process writing a variable that another process's
// wait condition reads is not finished, also when the condition reads its
// status() while the write evaluates it.

module top;
  process s;
  initial begin
    wait (s != null && s.status() != process::FINISHED);
    $display("%0t alive", $time);
  end
  initial #2 fork begin s = process::self(); #5; end join_none
endmodule

// CHECK: 2 alive
