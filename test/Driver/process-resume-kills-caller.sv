// RUN: talos %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=continued
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=continued

// IEEE 1800-2023 9.7. Evaluating the wait again kills the process
// inside resume() and both of its children. No caller returns.
// CHECK: KILLED KILLED KILLED
module top;
  process parent, waiter, other;
  int x;
  function automatic int watch(int v);
    if (v) parent.kill();
    return v;
  endfunction
  task automatic wake();
    waiter.resume();
    $display("task continued");
  endtask
  initial begin
    parent = process::self();
    fork
      begin waiter = process::self(); @(watch(x)); end
      begin other = process::self(); #20 $display("child continued"); end
    join_none
    #1 waiter.suspend();
    x = 1;
    wake();
    $display("parent continued");
  end
  initial #3 $display("%s %s %s", parent.status().name(),
                      waiter.status().name(), other.status().name());
endmodule
